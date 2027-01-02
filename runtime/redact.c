// See redact.h.
#include "redact.h"

#include <stdio.h>
#include <string.h>

#include "platform/platform.h"

typedef struct { char what[PLAT_PATH_MAX], tag[16]; } Secret;
static Secret g_secret[8];
static int g_nsecret;

void redact_reset(void) { g_nsecret = 0; }

void redact_add(const char *what, const char *tag) {
    size_t n = strlen(what);
    while (n && (what[n - 1] == '\\' || what[n - 1] == '/')) n--;
    if (n < 3 || n >= sizeof g_secret[0].what || g_nsecret == (int)(sizeof g_secret / sizeof *g_secret)) return;
    for (int i = 0; i < g_nsecret; i++)
        if (strlen(g_secret[i].what) == n && !memcmp(g_secret[i].what, what, n)) return;
    memcpy(g_secret[g_nsecret].what, what, n);
    g_secret[g_nsecret].what[n] = 0;
    snprintf(g_secret[g_nsecret].tag, sizeof g_secret[0].tag, "%s", tag);
    g_nsecret++;
}

static int fold(char c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c == '\\' ? '/' : c; }

static int same(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (fold(a[i]) != fold(b[i])) return 0;
    return 1;
}

static int private_key(const char *key, size_t n) {
    static const char *const keys[] = {"COOP", "COOP_HOST", "COOP_PORT", "COOP_PASSWORD", "COOP_NAME", "COOP_ROOM_CODE",
                                       "COOP_BROKER", "MOTION_SERVER"};
    for (size_t i = 0; i < sizeof keys / sizeof *keys; i++)
        if (n == strlen(keys[i]) && same(key, keys[i], n)) return 1;
    return 0;
}

int redact_private_setting(const char *key) { return private_key(key, strlen(key)); }

// A log can contain earlier settings, a failed connection or another player's address. Match the field even when
// the current settings differ. Keep the next line intact and the guest count after a listening port.
static size_t private_field(const char *s, size_t n, size_t *start) {
    if (n < 5) return 0;
    size_t k = 0;
    if (same(s, "coop", 4) || (n >= 6 && same(s, "motion", 6))) {
        while (k < n && (s[k] == '_' || (fold(s[k]) >= 'a' && fold(s[k]) <= 'z'))) k++;
        if (!private_key(s, k)) return 0;
        while (k < n && (s[k] == ' ' || s[k] == '\t')) k++;
        if (k == n || s[k++] != '=') return 0;
        while (k < n && (s[k] == ' ' || s[k] == '\t')) k++;
    } else if (n >= 8 && same(s, "on port ", 8)) {
        k = 8;
        while (k < n && s[k] >= '0' && s[k] <= '9') k++;
        if (k == 8) return 0;
        *start += 8;
        return k;
    } else {
        static const char *const labels[] = {"session: connected to ", "session: no such address: ", "connected from "};
        for (size_t i = 0; i < sizeof labels / sizeof *labels && !k; i++) {
            size_t len = strlen(labels[i]);
            if (n >= len && same(s, labels[i], len)) k = len;
        }
        if (!k) return 0;
    }
    *start += k;
    while (k < n && s[k] != '\r' && s[k] != '\n') k++;
    return k;
}

static int is_hex(char c) { return (c >= '0' && c <= '9') || (fold(c) >= 'a' && fold(c) <= 'f'); }
// A letter, digit or underscore; every byte of a character outside ASCII counts as one.
static int is_word(char c) { return (c >= '0' && c <= '9') || (fold(c) >= 'a' && fold(c) <= 'z') || c == '_' || (c & 0x80); }
static int is_mail(char c) { return is_word(c) || c == '.' || c == '+' || c == '-'; }
static int is_slash(char c) { return c == '/' || c == '\\'; }

// The length of the e-mail address that starts at text[i], 0 for none.
static size_t mail_at(const char *text, size_t i, size_t n) {
    if (!is_mail(text[i]) || (i && is_mail(text[i - 1]))) return 0;
    size_t j = i;
    while (j < n && is_mail(text[j])) j++;
    if (j == n || text[j] != '@') return 0;
    size_t host = ++j;
    while (j < n && (is_word(text[j]) || text[j] == '-')) j++;
    if (j == host || j == n || text[j] != '.') return 0;
    size_t rest = ++j;
    while (j < n && is_mail(text[j]) && text[j] != '+') j++;
    return j > rest ? j - i : 0;
}

// Where the path that ends in the .keys at text[i] starts, not before from: its drive letter when the line has one
// before it, else the file name (which may hold spaces) and the folders before it up to a space or quote.
static size_t keys_start(const char *text, size_t from, size_t i) {
    size_t j = i;
    while (j > from && !strchr("\r\n\"'<>|*?:", text[j - 1])) j--;
    if (j > from + 1 && text[j - 1] == ':' && is_slash(text[j]) && fold(text[j - 2]) >= 'a' && fold(text[j - 2]) <= 'z')
        return j - 2;
    j = i;
    while (j > from && (is_word(text[j - 1]) || (text[j - 1] && strchr(" .()[]-", text[j - 1])))) j--;
    if (j > from && is_slash(text[j - 1]))
        while (j > from && !strchr(" \t\r\n\"'<>", text[j - 1])) j--;
    return j;
}

void redact_text(RedactPut put, void *out, const char *text, size_t n) {
    size_t from = 0;   // everything before it is sent
    for (size_t i = 0; i < n;) {
        const char *tag = NULL;
        size_t start = i, len = 0;
        char c = fold(text[i]);
        if (c == 'c' || c == 's' || c == 'o' || c == 'm') {
            len = private_field(text + i, n - i, &start);
            if (len) tag = "<private>";
        }
        if (!tag && is_hex(text[i]) && (!i || !is_hex(text[i - 1]))) {
            size_t k = i;
            while (k < n && k - i <= 32 && is_hex(text[k])) k++;
            if (k - i == 32) tag = "<hex32>", len = 32;
        }
        if (!tag && (len = mail_at(text, i, n)) != 0) tag = "<email>";
        for (int k = 0; k < g_nsecret && !tag; k++) {
            len = strlen(g_secret[k].what);
            if (i + len <= n && same(text + i, g_secret[k].what, len)) tag = g_secret[k].tag;
        }
        if (!tag && text[i] == '.' && i + 5 <= n && same(text + i, ".keys", 5) && (i + 5 == n || !is_word(text[i + 5])))
            tag = "<keys>", len = 5, start = keys_start(text, from, i);
        if (!tag) { i++; continue; }
        put(out, text + from, start - from);
        put(out, tag, strlen(tag));
        from = i += len;
    }
    put(out, text + from, n - from);
}
