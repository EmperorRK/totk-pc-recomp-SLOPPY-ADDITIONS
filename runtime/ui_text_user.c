// Community translation files (ui_text_user.h, docs/translating.md). One file per language in <exe_dir>/lang:
//
//   @language = pl
//   @name = Polski
//   @translators = Jan Kowalski
//   @discord = jank
//   # English: Settings
//   UI_MENU_TITLE = Ustawienia
//
// "#" starts a comment line, "\n" in a value is a line break, "\\" a backslash. An empty value leaves the string to
// the built-in text. The id names come from ui_text_ids.inc, which tools/build_game.py writes from ui_text.h.
//
// A value is taken only when its printf conversions (%s, %d, %.1f, ...) are the English text's, in the same order: the
// menu passes the arguments of the English text to it, and another conversion would read the wrong argument or crash.
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "ui_text_user.h"

static const struct { const char *name; int id; } kIds[] = {
#define X(n) {#n, n},
#include "ui_text_ids.inc"
#undef X
};

// The translation files the repository ships (lang/*.txt, accepted from the community): tools/build_game.py embeds
// them, so they reach every install without a Setup step. A player's own file for the same language comes first.
static const struct { const char *file, *text; } kShipped[] = {
#include "ui_text_shipped.inc"
    {NULL, NULL}
};

// A value leaves room for the note the menu appends, as the catalog does (tests/ui_catalog_test.c).
enum { MAX_LANGS = 32, MAX_VALUE = UI_DESC_BYTES - 257 };

typedef struct {
    UiUserLang info;
    const char *text[UI_TEXT_COUNT];
} Lang;

typedef struct {
    int n;
    Lang *langs[MAX_LANGS];
} Table;

static _Atomic(Table *) g_table;
static atomic_uint g_generation;   // counts the reads of the folder
static PlatMutex g_load;   // one reader of the folder at a time

int ui_text_user_id(const char *name) {
    for (size_t i = 0; i < sizeof kIds / sizeof *kIds; i++)
        if (!strcmp(kIds[i].name, name)) return kIds[i].id;
    return -1;
}

static const char *id_name(int id) {
    for (size_t i = 0; i < sizeof kIds / sizeof *kIds; i++)
        if (kIds[i].id == id) return kIds[i].name;
    return NULL;
}

// The next printf conversion of s at or after *p ("%s", "%.1f", "%llu"), copied into out; 0 at the end. "%%" is text.
// A space flag is not read as one, so "50 % less" holds no conversion.
static int next_conv(const char *s, size_t *p, char out[16]) {
    for (size_t i = *p; s[i]; i++) {
        if (s[i] != '%') continue;
        if (s[i + 1] == '%') { i++; continue; }
        size_t j = i + 1;
        while (s[j] && strchr("-+#0", s[j])) j++;
        while (s[j] >= '0' && s[j] <= '9') j++;
        if (s[j] == '.') { j++; while (s[j] >= '0' && s[j] <= '9') j++; }
        while (s[j] && strchr("hlLzjtqI", s[j])) j++;
        if (s[j] && strchr("diouxXeEfFgGaAcsp", s[j])) {
            size_t k = j + 1 - i;
            if (k < 16) { memcpy(out, s + i, k); out[k] = 0; } else strcpy(out, "%?");
            *p = j + 1;
            return 1;
        }
    }
    return 0;
}

static int same_convs(const char *en, const char *t) {
    size_t a = 0, b = 0;
    char ca[16], cb[16];
    for (;;) {
        int ha = next_conv(en, &a, ca), hb = next_conv(t, &b, cb);
        if (ha != hb) return 0;
        if (!ha) return 1;
        if (strcmp(ca, cb)) return 0;
    }
}

// Unescapes v in place: \n, \t, \\ and \s (a space, for one at either end of a value, which the trim would drop);
// another backslash stays as it is.
static void unescape(char *v) {
    char *w = v;
    for (char *r = v; *r; r++) {
        if (*r == '\\' && (r[1] == 'n' || r[1] == 't' || r[1] == 's' || r[1] == '\\')) {
            r++;
            *w++ = *r == 'n' ? '\n' : *r == 't' ? '\t' : *r == 's' ? ' ' : '\\';
        } else {
            *w++ = *r;
        }
    }
    *w = 0;
}

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) s[--n] = 0;
    return s;
}

// Parses one file into a new Lang. The strings point into buf, which the Lang keeps.
static Lang *parse(char *buf, const char *file) {
    Lang *L = calloc(1, sizeof *L);
    if (!L) return NULL;
    L->info.file = file;
    L->info.translators = L->info.discord = "";
    if (!memcmp(buf, "\xEF\xBB\xBF", 3)) buf += 3;
    int line_no = 0;
    for (char *line = buf; line && *line;) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        line_no++;
        char *s = trim(line);
        line = next;
        if (!*s || *s == '#') continue;
        char *eq = strchr(s, '=');
        if (!eq) {
            rt_log("lang: %s line %d has no '=': left out", file, line_no);
            L->info.skipped++;
            continue;
        }
        *eq = 0;
        char *key = trim(s), *val = trim(eq + 1);
        unescape(val);
        if (*key == '@') {
            if (!strcmp(key, "@language")) L->info.code = val;
            else if (!strcmp(key, "@name")) L->info.name = val;
            else if (!strcmp(key, "@translators")) L->info.translators = val;
            else if (!strcmp(key, "@discord")) L->info.discord = val;
            continue;   // other @ keys (@version, @notes) are for people
        }
        if (!*val) continue;
        int id = ui_text_user_id(key);
        if (id < 0) {
            rt_log("lang: %s line %d: no menu text is called %s (renamed or removed): left out", file, line_no, key);
            L->info.skipped++;
            continue;
        }
        if (strlen(val) > MAX_VALUE) {
            rt_log("lang: %s line %d: %s is over %d bytes: left out", file, line_no, key, MAX_VALUE);
            L->info.skipped++;
            continue;
        }
        if (!same_convs(ui_text_in("en", (UiTextId)id), val)) {
            rt_log("lang: %s line %d: %s must keep the English text's %%-placeholders in their order: left out", file,
                   line_no, key);
            L->info.skipped++;
            continue;
        }
        if (!L->text[id]) L->info.strings++;
        L->text[id] = val;
    }
    if (!L->info.code || !*L->info.code) {
        rt_log("lang: %s has no @language line: left out", file);
        free(L);
        return NULL;
    }
    if (!strcmp(L->info.code, "en")) {
        rt_log("lang: %s: English is the text every file is checked against and stays as built: left out", file);
        free(L);
        return NULL;
    }
    if (!L->info.name || !*L->info.name) L->info.name = L->info.code;
    return L;
}

typedef struct { char names[MAX_LANGS][128]; int n; } Names;

static int collect(const char *name, void *ctx) {
    Names *ns = ctx;
    if (!strncmp(name, "template-", 9)) return 1;   // an export, not a translation
    if (ns->n < MAX_LANGS && strlen(name) < sizeof ns->names[0]) snprintf(ns->names[ns->n++], 128, "%s", name);
    return 1;
}

static int cmp_names(const void *a, const void *b) { return strcmp(a, b); }

int ui_text_user_dir(char *out, size_t cap) {
    char exe[PLAT_PATH_MAX];
    if (!plat_exe_path(exe, sizeof exe)) return 0;
    char *sep = plat_last_sep(exe);
    if (!sep) return 0;
    *sep = 0;
    return snprintf(out, cap, "%s/lang", exe) < (int)cap;
}

static int has(const Table *t, const char *code) {
    for (int k = 0; k < t->n; k++)
        if (!strcmp(t->langs[k]->info.code, code)) return 1;
    return 0;
}

static void add(Table *t, Lang *L) {
    L->info.builtin = ui_text_builtin(L->info.code, UI_MENU_TITLE);   // a catalog language: the file corrects it
    t->langs[t->n++] = L;
    rt_log("lang: %s%s: %s (%s), %d strings%s, by %s", L->info.shipped ? "shipped " : "", L->info.file, L->info.name,
           L->info.code, L->info.strings, L->info.builtin ? " over the built-in text" : "",
           *L->info.translators ? L->info.translators : "?");
}

static Table *load_dir(const char *dir) {
    Table *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    Names *ns = calloc(1, sizeof *ns);
    if (!ns) return t;
    if (dir) plat_file_list(dir, ".txt", collect, ns);
    qsort(ns->names, (size_t)ns->n, sizeof ns->names[0], cmp_names);
    for (int i = 0; i < ns->n; i++) {
        char path[PLAT_PATH_MAX + 160];
        snprintf(path, sizeof path, "%s/%s", dir, ns->names[i]);
        uint64_t size = 0;
        char *buf = (char *)plat_file_read(path, &size);
        if (!buf) continue;
        char *file = strdup(ns->names[i]);
        Lang *L = file ? parse(buf, file) : NULL;
        if (!L) { free(buf); free(file); continue; }
        if (has(t, L->info.code)) {
            rt_log("lang: %s is a second file for %s: left out", file, L->info.code);
            free(L), free(buf), free(file);
            continue;
        }
        add(t, L);
    }
    free(ns);
    for (size_t i = 0; kShipped[i].file && t->n < MAX_LANGS; i++) {
        char *buf = strdup(kShipped[i].text);
        Lang *L = buf ? parse(buf, kShipped[i].file) : NULL;
        if (!L) { free(buf); continue; }
        L->info.shipped = 1;
        if (has(t, L->info.code)) {
            rt_log("lang: the shipped %s gives way to the lang folder's file for %s", kShipped[i].file, L->info.code);
            free(L), free(buf);
            continue;
        }
        add(t, L);
    }
    return t;
}

void ui_text_user_reload_from(const char *dir) {
    plat_mutex_lock(&g_load);
    Table *t = load_dir(dir);
    if (t) atomic_store_explicit(&g_table, t, memory_order_release);   // the old table is kept: see the header
    atomic_fetch_add(&g_generation, 1);
    plat_mutex_unlock(&g_load);
}

void ui_text_user_reload(void) {
    char dir[PLAT_PATH_MAX];
    ui_text_user_reload_from(ui_text_user_dir(dir, sizeof dir) ? dir : NULL);
}

static Table *table(void) {
    static atomic_int state;   // 0 not read, 1 reading, 2 read
    Table *t = atomic_load_explicit(&g_table, memory_order_acquire);
    if (t) return t;
    int expect = 0;
    if (atomic_compare_exchange_strong(&state, &expect, 1)) {
        ui_text_user_reload();
        if (!atomic_load_explicit(&g_table, memory_order_acquire)) {
            static Table empty;
            atomic_store_explicit(&g_table, &empty, memory_order_release);
        }
        atomic_store(&state, 2);
    }
    // Another thread may still be reading the folder: until it is done, lookups get the catalog's text.
    return atomic_load_explicit(&g_table, memory_order_acquire);
}

unsigned ui_text_user_generation(void) { return atomic_load(&g_generation); }

int ui_text_user_count(void) {
    Table *t = table();
    return t ? t->n : 0;
}

const UiUserLang *ui_text_user_at(int i) {
    Table *t = table();
    return t && i >= 0 && i < t->n ? &t->langs[i]->info : NULL;
}

static Lang *find(const char *code) {
    Table *t = table();
    if (!t || !code) return NULL;
    for (int i = 0; i < t->n; i++)
        if (!strcmp(t->langs[i]->info.code, code)) return t->langs[i];
    return NULL;
}

const UiUserLang *ui_text_user_find(const char *code) {
    Lang *L = find(code);
    return L ? &L->info : NULL;
}

const char *ui_text_user_get(const char *lang, UiTextId id) {
    if ((unsigned)id >= UI_TEXT_COUNT) return NULL;
    Lang *L = find(lang);
    return L ? L->text[id] : NULL;
}

void ui_text_user_visit(const char *lang, void (*visit)(void *ctx, const char *text), void *ctx) {
    Lang *L = find(lang);
    if (!L) return;
    // The menu shows these too, and a name can hold characters no menu text has.
    visit(ctx, L->info.name);
    visit(ctx, L->info.translators);
    visit(ctx, L->info.discord);
    for (int id = 0; id < (int)UI_TEXT_COUNT; id++)
        if (L->text[id]) visit(ctx, L->text[id]);
}

// A growing text buffer for the export (open_memstream is missing from the Windows C runtime).
typedef struct { char *p; size_t n, cap; int bad; } Buf;

static void put(Buf *b, const char *s, size_t n) {
    if (b->bad) return;
    if (b->n + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 1 << 16;
        while (b->n + n + 1 > cap) cap *= 2;
        char *p = realloc(b->p, cap);
        if (!p) { b->bad = 1; return; }
        b->p = p, b->cap = cap;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}

static void puts_(Buf *b, const char *s) { put(b, s, strlen(s)); }

// One value with \ and line breaks escaped and a space at either end as \s, as parse reads it back.
static void put_value(Buf *b, const char *v) {
    const char *end = v + strlen(v);
    for (const char *s = v; *s; s++) {
        if (*s == ' ' && (s == v || s == end - 1)) puts_(b, "\\s");
        else if (*s == '\n') puts_(b, "\\n");
        else if (*s == '\t') puts_(b, "\\t");
        else if (*s == '\\') puts_(b, "\\\\");
        else put(b, s, 1);
    }
}

int ui_text_user_export(const char *lang, char *out, size_t cap) {
    char dir[PLAT_PATH_MAX];
    if (!ui_text_user_dir(dir, sizeof dir)) return 0;
    plat_file_mkdir_p(dir);
    if (snprintf(out, cap, "%s/template-%s.txt", dir, lang) >= (int)cap) return 0;
    const UiUserLang *u = ui_text_user_find(lang);
    const int en = !strcmp(lang, "en");
    Buf b = {0};
    puts_(&b, "# TotK Recomp menu translation. How to write one and get credited: docs/translating.md\n"
              "# Rename this file to <language code>.txt (pl.txt), fill in the values and keep the %s / %d "
              "placeholders.\n# An empty value shows the English text. Lines starting with # are notes for you.\n\n");
    char head[1024];
    snprintf(head, sizeof head, "@language = %s\n@name = %s\n@translators = %s\n@discord = %s\n@version = %s\n",
             en ? "" : lang, en ? "" : u && strcmp(u->name, u->code) ? u->name : menu_lang_name(lang),
             u ? u->translators : "",
             u ? u->discord : "", rt_port_label);
    puts_(&b, head);
    for (int id = UI_MENU_FIRST; id <= UI_MENU_LAST_ID; id++) {
        const char *name = id_name(id), *english = ui_text_in("en", (UiTextId)id);
        if (!name || !english || !*english) continue;
        puts_(&b, "\n# English: ");
        put_value(&b, english);
        puts_(&b, "\n");
        puts_(&b, name);
        puts_(&b, " = ");
        if (!en && (ui_text_user_get(lang, (UiTextId)id) || ui_text_builtin(lang, (UiTextId)id)))
            put_value(&b, ui_text_in(lang, (UiTextId)id));
        puts_(&b, "\n");
    }
    int ok = !b.bad && b.p && plat_file_write(out, b.p, b.n);
    free(b.p);
    return ok;
}
