#include "vk_skip.h"

#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"

enum { VS, FS, CS, KINDS, MOST = 16 };
typedef struct { uint64_t digits; uint8_t n, told; } Id;        // the last n hex digits of `digits`
static struct { Id id[MOST]; int n; } lists[KINDS];
static const char *const KEY[KINDS] = {"TOTK_SKIP_VS", "TOTK_SKIP_FS", "TOTK_SKIP_CS"}, *const NAME[KINDS] = {"vs", "fs", "cs"};

static int any_list = 1;        // or nobody asked yet
static PlatOnce once = PLAT_ONCE_INIT;

static int hex(const char *s, size_t n, uint64_t *out) {
    static const char DIGITS[] = "0123456789abcdefABCDEF";
    if (n > 16) return 0;
    uint64_t v = 0;
    for (const char *end = s + n; s < end; s++) {
        const char *d = memchr(DIGITS, *s, sizeof DIGITS - 1);
        if (!d) return 0;
        v = v << 4 | (uint64_t)(d - DIGITS < 16 ? d - DIGITS : d - DIGITS - 6);
    }
    return *out = v, 1;
}

static void read_list(int k) {
    static const char BETWEEN[] = ", \t";
    const char *s = cfg_get(KEY[k]);
    for (size_t len; s && (s += strspn(s, BETWEEN), len = strcspn(s, BETWEEN)); s += len) {
        uint64_t v;
        if (!hex(s, len, &v)) {
            rt_log("vk: skip_%s: \"%.*s\" is not 1 to 16 hex digits; ignored", NAME[k], (int)len, s);
        } else if (lists[k].n == MOST) {
            rt_log("vk: skip_%s: more than %d ids; the rest are ignored", NAME[k], MOST);
            return;
        } else {
            lists[k].id[lists[k].n++] = (Id){.digits = v, .n = (uint8_t)len};
            rt_log("vk: skip_%s: %s of shaders whose id starts with %.*s are skipped (%s)", NAME[k],
                   k == CS ? "dispatches" : "draws", (int)len, s, KEY[k]);
        }
    }
}

static void read_all(void *arg) {
    (void)arg;
    int any = 0;
    for (int k = 0; k < KINDS; k++) read_list(k), any |= lists[k].n;
    __atomic_store_n(&any_list, any != 0, __ATOMIC_RELEASE);
}

static int listed(int k, const GfxShader *s) {
    if (!s || !lists[k].n) return 0;
    uint64_t id;
    memcpy(&id, gfx_shader_input_id(s), sizeof id);
    id = __builtin_bswap64(id);         // as the pass marks print it
    for (Id *e = lists[k].id, *end = e + lists[k].n; e < end; e++) {
        if (id >> (64 - 4 * e->n) != e->digits) continue;
        if (!__atomic_exchange_n(&e->told, 1, __ATOMIC_RELAXED))
            rt_log("vk: skip_%s: skipped a %s of %s %016llx (%s); later ones are not logged", NAME[k],
                   k == CS ? "dispatch" : "draw", NAME[k], (unsigned long long)id, KEY[k]);
        return 1;
    }
    return 0;
}

static int lists_there(void) {
    if (__builtin_expect(!__atomic_load_n(&any_list, __ATOMIC_ACQUIRE), 1)) return 0;
    return plat_once(&once, read_all, NULL), 1;
}

int vksk_draw(const GfxShader *vs, const GfxShader *fs) { return lists_there() && (listed(VS, vs) || listed(FS, fs)); }
int vksk_dispatch(const GfxShader *cs) { return lists_there() && listed(CS, cs); }
