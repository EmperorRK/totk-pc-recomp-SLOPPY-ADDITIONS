// The text of totk.ini. A file is a row of lines that end in LF, CR or CRLF, also mixed, as the setup takes them. The game
// (cfg.c cfg_load) and an edit read a line through the same ini_read, so what a save writes is what the next start finds.
#include "cfg_ini.h"

#include <stdlib.h>
#include <string.h>

#include "cfg_own.h"

static int blank(char c) { return c == ' ' || c == '\t' || c == '\r'; }

static IniSpan trimmed(IniSpan s) {
    while (s.n && blank(*s.at)) s.at++, s.n--;
    while (s.n && blank(s.at[s.n - 1])) s.n--;
    return s;
}

static size_t mark_size(const char *p, size_t n) { return n >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3) ? 3 : 0; }

IniReader ini_reader(const char *file, size_t size) { return (IniReader){file, file, file + size, 0}; }

int ini_next(IniReader *r, IniLine *out) {
    if (r->at == r->stop) return 0;
    const char *start = r->at, *p = start;
    while (p < r->stop && *p != '\n' && *p != '\r') p++;
    const char *end = p;
    if (p < r->stop) p += p[0] == '\r' && p + 1 < r->stop && p[1] == '\n' ? 2 : 1;
    size_t mark = start == r->file ? mark_size(start, (size_t)(end - start)) : 0;
    const char *text = start + mark, *zero = memchr(text, 0, (size_t)(end - text));
    out->whole = (IniSpan){start, (size_t)(p - start)};
    out->end = (IniSpan){end, (size_t)(p - end)};
    out->text = trimmed((IniSpan){text, (size_t)((zero ? zero : end) - text)});
    out->number = ++r->number;
    r->at = p;
    return 1;
}

// "key = value" into its two sides. 0 without a =.
static int split(IniSpan text, IniSpan *key, IniSpan *value) {
    const char *is = text.n ? memchr(text.at, '=', text.n) : NULL;
    if (!is) return 0;
    *key = trimmed((IniSpan){text.at, (size_t)(is - text.at)});
    *value = trimmed((IniSpan){is + 1, text.n - (size_t)(is + 1 - text.at)});
    if (key->n >= CFG_PREFIX_LEN && cfg_same(key->at, CFG_PREFIX_LEN, CFG_PREFIX))
        key->at += CFG_PREFIX_LEN, key->n -= CFG_PREFIX_LEN;
    if (value->n >= 2 && value->at[0] == '"' && value->at[value->n - 1] == '"') value->at++, value->n -= 2;
    return 1;
}

static int comment(IniSpan text) { return text.n && (*text.at == '#' || *text.at == ';'); }

int ini_read(const IniLine *l, IniSpan *key, IniSpan *value) {
    IniSpan t = l->text;
    if (!t.n || comment(t)) return INI_NOTHING;
    if (*t.at != '[') return split(t, key, value) ? INI_SETTING : INI_BROKEN;
    const char *close = memchr(t.at, ']', t.n);
    if (!close) return INI_NOTHING;
    *key = trimmed((IniSpan){t.at + 1, (size_t)(close - t.at - 1)});
    return INI_SECTION;
}

// "# key = value": the example of a setting that totk.ini.example's lines are.
static int example(IniSpan text, IniSpan *key) {
    IniSpan value;
    if (!comment(text)) return 0;
    text = trimmed((IniSpan){text.at + 1, text.n - 1});
    return !comment(text) && !(text.n && *text.at == '[') && split(text, key, &value);
}

// ---- editing

typedef struct { char *at; size_t n, room; int failed; } Text;

static void put(Text *t, const char *s, size_t n) {
    if (t->failed || t->n + n > t->room) {
        size_t room = (t->n + n) * 2;
        char *more = t->failed ? NULL : realloc(t->at, room);
        if (!more) {
            t->failed = 1;
            return;
        }
        t->at = more, t->room = room;
    }
    memcpy(t->at + t->n, s, n);
    t->n += n;
}
static void put_text(Text *t, const char *s) { put(t, s, strlen(s)); }
static void put_span(Text *t, IniSpan s) { put(t, s.at, s.n); }

// Before a new line: the one before it has an end.
static void close_line(Text *t, const char *eol) {
    if (t->n && t->at[t->n - 1] != '\n' && t->at[t->n - 1] != '\r') put_text(t, eol);
}

// " = value". Reading takes blanks and one pair of quotes off, so a value that has them itself is put into quotes, and a
// line's end inside a value would start a line of its own.
static void put_value(Text *t, const char *v) {
    size_t n = strlen(v);
    int quotes = n && (blank(v[0]) || blank(v[n - 1]) || (n >= 2 && v[0] == '"' && v[n - 1] == '"'));
    put_text(t, quotes ? " = \"" : " = ");
    for (size_t i = 0; i < n; i++) put(t, v[i] == '\n' || v[i] == '\r' ? " " : v + i, 1);
    if (quotes) put_text(t, "\"");
}

static void put_setting(Text *t, const IniChange *c, const char *eol) {
    for (const char *k = c->key; *k; k++) put(t, (char[]){cfg_lower(*k)}, 1);
    put_value(t, c->value);
    put_text(t, eol);
}

// Where the change of one setting goes. Lines count from 0.
typedef struct {
    int line;      // the setting's own line, the last one if it has several; -1: none
    int example;   // the last example of it in its section; -1: none
    int home;      // the first change with the same section: its tail counts for all of them
    int tail;      // the last line of the section that is not blank; -1: the file has no such section
    int next;      // the next change that goes behind the same line; -1: the last
    int done;
} Place;

static int find(const IniChange *c, int n, IniSpan key) {
    for (int i = 0; i < n; i++)
        if (cfg_same(key.at, key.n, c[i].key)) return i;
    return -1;
}

static int find_section(const IniChange *c, int n, IniSpan name) {
    for (int i = 0; i < n; i++)
        if (c[i].section && cfg_same(name.at, name.n, c[i].section)) return i;
    return -1;
}

static void find_places(const char *file, size_t size, const IniChange *c, Place *at, int n) {
    IniReader r = ini_reader(file, size);
    IniLine l;
    IniSpan key, value;
    int in = -1;   // the home of the section around this line
    for (int i = 0; i < n; i++) {
        IniSpan name = {c[i].section, c[i].section ? strlen(c[i].section) : 0};
        at[i] = (Place){-1, -1, c[i].section ? find_section(c, n, name) : i, -1, -1, 0};
    }
    for (int i = 0; ini_next(&r, &l); i++) {
        int is = ini_read(&l, &key, &value), hit = -1;
        if (is == INI_SECTION) in = find_section(c, n, key);
        if (is == INI_SETTING && (hit = find(c, n, key)) >= 0) at[hit].line = i;
        if (in < 0) continue;
        if (l.text.n) at[in].tail = i;
        if (is == INI_NOTHING && example(l.text, &key) && (hit = find(c, n, key)) >= 0 && at[hit].home == in)
            at[hit].example = i;
    }
}

// One line of the old file, changed if it is the line of a change.
static void copy_line(Text *t, const IniLine *l, int i, const IniChange *c, const Place *at, int n) {
    IniSpan key, value;
    int hit = ini_read(l, &key, &value) == INI_SETTING ? find(c, n, key) : -1;
    if (hit >= 0 && at[hit].line == i && c[hit].value) {
        const char *is = memchr(l->text.at, '=', l->text.n);
        while (is > l->text.at && blank(is[-1])) is--;
        put(t, l->whole.at, (size_t)(is - l->whole.at));   // the indentation and the name as the player wrote them
        put_value(t, c[hit].value);
        put_span(t, l->end);
    } else if (hit >= 0 && (!c[hit].value || (!*c[hit].value && value.n))) {
        // Taken out: a setting that is reset, and the values above a line that is empty now, which would count again.
        if (l->number == 1) put(t, l->whole.at, mark_size(l->whole.at, l->whole.n));   // the mark is the file's
    } else {
        put_span(t, l->whole);
    }
}

char *ini_edit(const char *file, size_t size, const IniChange *c, int n, size_t *out_size) {
    int lines = 0;
    const char *eol = "\n";   // new lines end as the first one does
    IniLine l;
    for (IniReader r = ini_reader(file, size); ini_next(&r, &l); lines++)
        if (!lines && l.end.n) eol = l.end.n == 2 ? "\r\n" : *l.end.at == '\r' ? "\r" : "\n";
    Place *at = malloc((size_t)(n + 1) * sizeof *at);
    int *behind = malloc((size_t)(lines + 1) * sizeof *behind);   // the first change to go behind each line; -1: none
    Text t = {malloc(size + 256), 0, size + 256, 0};
    if (!at || !behind || !t.at) {
        free(at), free(behind), free(t.at);
        return NULL;
    }
    find_places(file, size, c, at, n);
    for (int i = 0; i < lines; i++) behind[i] = -1;
    for (int i = n - 1; i >= 0; i--) {   // backwards, so each line's list is in the order of the changes
        int to = at[i].example >= 0 ? at[i].example : at[at[i].home].tail;
        if (!c[i].value || at[i].line >= 0) at[i].done = 1;
        else if (to >= 0) at[i].next = behind[to], behind[to] = i, at[i].done = 1;
    }
    IniReader r = ini_reader(file, size);
    for (int i = 0; ini_next(&r, &l); i++) {
        copy_line(&t, &l, i, c, at, n);
        for (int k = behind[i]; k >= 0; k = at[k].next) close_line(&t, eol), put_setting(&t, &c[k], eol);
    }
    // What the file has no section for: one new section for all that belong there, at the end
    for (int i = 0; i < n; i++) {
        if (at[i].done) continue;
        close_line(&t, eol);
        if (c[i].section) {
            if (t.n) put_text(&t, eol);
            put_text(&t, "["), put_text(&t, c[i].section), put_text(&t, "]"), put_text(&t, eol);
        }
        for (int k = i; k < n; k++)
            if (!at[k].done && at[k].home == at[i].home) put_setting(&t, &c[k], eol), at[k].done = 1;
    }
    free(at), free(behind);
    if (t.failed) {
        free(t.at);
        return NULL;
    }
    *out_size = t.n;
    return t.at;
}
