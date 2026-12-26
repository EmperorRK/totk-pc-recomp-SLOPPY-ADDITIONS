// totk.exe --plugin-init DIR, the service run of tools/exefs_plugins.py: runs the inits of the mods' plugins once, as
// the start of the game runs them (plugin_init.c), writes down what they did and ends before any code of the game, the
// graphics or the audio. The tool checks the record and turns the hooks in it into the plugin's patch set.
// TOTK_PLUGIN_ONLY names the plugin module to run ("-": none), so a plugin that hangs or crashes spoils only its own
// record; the others stay loaded, as they are at play. TOTK_PLUGIN_TICK_OFFSET is added to every GetSystemTick, so that
// a second run gets its aliases at other addresses and the tool can tell addresses from constants.
//
// DIR gets
//   record.json         the modules, the words the inits changed in the game's modules, the aliases, what was asked for
//   plugin<N>.pre.img   a plugin as it was loaded and linked
//   plugin<N>.img       the same after the inits
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "dispatch.h"
#include "host.h"
#include "kernel.h"
#include "platform/platform.h"
#include "plugin_env.h"

static uint8_t **before;        // the modules before the inits
static uint32_t ran;            // by module number: its init was started
_Static_assert(RT_MAX_MODULES <= 32, "one bit for each module");

static FILE *create(const char *name) {
    char path[PLAT_PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", rt_config()->plugin_init, name);
    FILE *f = fopen(path, "wb");
    if (!f) rt_fatal("plugin-init: cannot write %s", path);
    return f;
}

static void finish(FILE *f, const char *name) {
    int bad = ferror(f);
    if (fclose(f) || bad) rt_fatal("plugin-init: cannot write %s", name);
}

static void save_image(const char *name, const void *bytes, uint64_t size) {
    FILE *f = create(name);
    fwrite(bytes, 1, size, f);
    finish(f, name);
}

// ---- JSON
// The separator before the next element of a list or object; *n counts them.
static void next(FILE *f, int *n, const char *separator) {
    if ((*n)++) fputs(separator, f);
}

static void text(FILE *f, const char *s) {
    putc('"', f);
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p < 0x20) fprintf(f, "\\u%04x", *p);
        else if (*p == '"' || *p == '\\') fprintf(f, "\\%c", *p);
        else putc(*p, f);
    }
    putc('"', f);
}

static void address(FILE *f, const char *key, uint64_t v) { fprintf(f, "\"%s\": \"%#llx\"", key, (unsigned long long)v); }
static void truth(FILE *f, const char *key, int v) { fprintf(f, "\"%s\": %s", key, v ? "true" : "false"); }

static void count(FILE *f, int *n, const char *key, uint64_t calls) {
    if (!calls) return;
    next(f, n, ", ");
    text(f, key);
    fprintf(f, ": %llu", (unsigned long long)calls);
}

// ---- the parts of the record
static void plugin_fields(FILE *f, int i, int images) {
    const RtLoaded *m = ldr_module(i);
    fputs(", ", f);
    truth(f, "ran", ran >> i & 1);
    if (images) {
        const void *now = (const void *)(uintptr_t)m->base;
        char name[64], pre[64], sum[65];
        snprintf(name, sizeof name, "%s.img", m->name);
        snprintf(pre, sizeof pre, "%s.pre.img", m->name);
        save_image(name, now, m->size);
        if (before) save_image(pre, before[i], m->size);
        plugin_sha256(m->base, m->size, sum);
        fprintf(f, ", \"image\": \"%s\", \"image_sha256\": \"%s\", \"pre_image\": \"%s\"", name, sum, pre);
    }
    // where its lifted functions start: a hook may jump straight to one
    RtModule linked[RT_MAX_MODULES];
    for (int k = rt_linked_modules(linked, RT_MAX_MODULES) - 1; k >= 0; k--) {
        if (strcmp(linked[k].name, m->name)) continue;
        int n = 0;
        fputs(", \"functions\": [", f);
        for (uint64_t j = 0; j < linked[k].count; j++) {
            next(f, &n, ", ");
            fprintf(f, "\"%#llx\"", (unsigned long long)(linked[k].addrs[j] - m->base));
        }
        putc(']', f);
    }
}

static void module(FILE *f, int i, int images) {
    const RtLoaded *m = ldr_module(i);
    fputs("{\"name\": ", f);
    text(f, m->name);
    const struct { const char *key; uint64_t v; } at[] = {
        {"base", m->base}, {"size", m->size}, {"text_end", m->text_end}, {"data_off", m->data_off}, {"init", m->init},
    };
    for (size_t k = 0; k < sizeof at / sizeof *at; k++) {
        fputs(", ", f);
        address(f, at[k].key, at[k].v);
    }
    fputs(", ", f);
    truth(f, "plugin", m->plugin);
    if (m->plugin) plugin_fields(f, i, images);
    for (int k = 0; k < rt_layout_count; k++)
        if (rt_layout[k].file && !strcmp(rt_layout[k].name, m->name)) {
            fputs(", \"file\": ", f);
            text(f, rt_layout[k].file);
            fprintf(f, ", \"nso_sha256\": \"%s\"", rt_layout[k].sha256);
        }
    putc('}', f);
}

// Every word an init changed in module i, a module of the game. fn_start: a lifted function starts there, so a branch
// written over it replaces the whole function.
static void changed_words(FILE *f, int i, int *n) {
    const RtLoaded *m = ldr_module(i);
    const uint8_t *now = (const uint8_t *)(uintptr_t)m->base;
    for (uint64_t page = 0; (page = plugin_changed_page(m, before[i], page)) < m->size; page += PLUGIN_PAGE)
        for (uint64_t at = page; at < page + PLUGIN_PAGE; at += 4) {
            uint32_t was, is;
            memcpy(&was, before[i] + at, 4);
            memcpy(&is, now + at, 4);
            if (was == is) continue;
            next(f, n, ",");
            fputs("\n  {\"module\": ", f);
            text(f, m->name);
            fputs(", ", f);
            address(f, "offset", at);
            fprintf(f, ", \"old\": \"%#010x\", \"new\": \"%#010x\", ", was, is);
            truth(f, "fn_start", rt_dispatch_lookup(m->base + at) != NULL);
            putc('}', f);
        }
}

static void write_record(const char *refused) {
    const PluginEnv *e = &plugin_env;
    int n = 0;
    plugin_env_publish(0);
    FILE *f = create("record.json");
    // The first field is the mark of files made from the game (tools/check_content.py), which stay out of the
    // repository; in two parts here, or this source would carry it as well.
    fprintf(f, "{\n\"marker\": \"%s%s\",\n\"game_version\": %d,\n", "TOTK_RECOMP_", "GENERATED_FROM_GAME_CODE",
            rt_game_version);
    address(f, "tick_offset", rt_svc_tick_offset);
    fputs(",\n\"refused\": ", f);
    if (refused) text(f, refused);
    else fputs("null", f);
    const struct { const char *key; RtRange r; } places[] = {{"rtld", e->rtld}, {"pool", e->pool}};
    for (int i = 0; i < 2; i++) {
        fprintf(f, ",\n\"%s\": {", places[i].key);
        address(f, "base", places[i].r.base);
        fputs(", ", f);
        address(f, "size", places[i].r.size);
        putc('}', f);
    }
    fputs(",\n\"modules\": [", f);
    for (int i = 0; i < ldr_count(); i++) {
        next(f, &n, ",");
        fputs("\n  ", f);
        module(f, i, !refused);
    }
    fputs("\n],\n\"writes\": [", f);
    n = 0;
    for (int i = 0; before && i < ldr_count(); i++)
        if (!ldr_module(i)->plugin) changed_words(f, i, &n);
    fputs("\n],\n\"aliases\": [", f);
    n = 0;
    for (const PluginAlias *al = e->alias; al < e->alias + e->naliases; al++) {
        next(f, &n, ",");
        fputs("\n  {", f);
        address(f, "dst", al->dst);
        fputs(", ", f);
        address(f, "src", al->src);
        fputs(", ", f);
        address(f, "size", al->size);
        fputs(", ", f);
        truth(f, "unmapped", !al->seen);
        putc('}', f);
    }
    char key[16];
    fputs("\n],\n\"svcs\": {", f);
    n = 0;
    for (int i = 0; i < PLUGIN_SVCS; i++) snprintf(key, sizeof key, "%#x", i), count(f, &n, key, e->svc[i]);
    fputs("},\n\"get_info\": {", f);
    n = 0;
    for (int i = 0; i < PLUGIN_INFOS; i++) snprintf(key, sizeof key, "%d", i), count(f, &n, key, e->info[i]);
    snprintf(key, sizeof key, "%u", PLUGIN_INFO_PROCESS);
    count(f, &n, key, e->info_process);
    fputs("},\n\"imports\": {", f);
    n = 0;
    for (int i = 0; i < e->nimports; i++) {   // also those called only outside an init, with 0
        next(f, &n, ", ");
        text(f, e->import[i].name);
        fprintf(f, ": %llu", (unsigned long long)e->import[i].calls);
    }
    fputs("}\n}\n", f);
    finish(f, "record.json");
}

// ---- the run
static void end(int code) {
    fflush(NULL);
    plat_exit(code);
}

static void refused(const char *why) {
    write_record(why);
    end(3);
}

void plugin_init_setup(void) {
    if (!plugin_env_in_layout())
        rt_fatal("plugin-init: this build's layout has no plugin module (recomp/gen.py --plugins)");
    plat_file_mkdir_p(rt_config()->plugin_init);
    const char *offset = cfg_get("TOTK_PLUGIN_TICK_OFFSET");
    if (offset) rt_svc_tick_offset = strtoull(offset, NULL, 0);
    plugin_env_refused = refused;
    plugin_env_open();
}

// In place of the constructors of the game: sdk's init and then the plugins', the last loaded first (plugin_init.c
// plugins_start).
void plugin_init_run(Cpu *c, const RtLoaded *sdk) {
    rt_log("plugin-init: ENTER %s DT_INIT", sdk->name);
    rt_call(c, sdk->init, 0);
    before = plugin_copies(1);
    const char *only = cfg_get("TOTK_PLUGIN_ONLY");
    for (int i = ldr_count(); i-- > 0;) {
        const RtLoaded *m = ldr_module(i);
        if (!m->plugin) continue;
        if (only && *only && strcmp(only, m->name)) {
            rt_log("plugin-init: %s stays loaded, its init does not run (TOTK_PLUGIN_ONLY=%s)", m->name, only);
            continue;
        }
        ran |= 1u << i;
        if (!m->init) plugin_env_refuse("a plugin without DT_INIT");
        rt_log("plugin-init: ENTER %s DT_INIT at %#llx (%llu init_array entries)", m->name, (unsigned long long)m->init,
               (unsigned long long)(m->init_array_size / 8));
        plugin_env_run(c, m);
        rt_log("plugin-init: %s DT_INIT returned", m->name);
    }
    write_record(NULL);
    rt_log("plugin-init: record written to %s (%d process-memory maps, %d still mapped)", rt_config()->plugin_init,
           plugin_env.naliases, plugin_env_mapped());
    end(0);
}
