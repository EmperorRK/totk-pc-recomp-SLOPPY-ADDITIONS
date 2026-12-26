// The binding map (input_map.h): names, bind lines, the menu's edits, and what a set of held keys or buttons presses.
// Nothing here knows a window system or SDL.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input_map.h"

enum { FULL = 32767, FULL_DIAGONAL = 23170 };   // a straight push and each axis of a diagonal one (FULL / sqrt 2)
#define MOUSE_FULL_COUNTS 3000.0                // counts a second that push the stick all the way at sensitivity 1
enum { BUTTONS = B_SL_LEFT };                   // actions below this are buttons of the pad state

// ---- names ----

#define NAME_OF(id, name) [id] = name,
static const char *const action_names[ACTION_COUNT] = {INPUT_ACTIONS(NAME_OF)};
static const char *const key_names[KEY_COUNT] = {INPUT_KEYS(NAME_OF)};
static const char *const pad_names[PAD_COUNT] = {INPUT_PADS(NAME_OF)};
static const char *const letter_names[4] = {[B_A] = "face_a", [B_B] = "face_b", [B_X] = "face_x", [B_Y] = "face_y"};

static const char *name_at(const char *const *names, int count, int id) {
    return (unsigned)id < (unsigned)count ? names[id] : NULL;
}

// The id of name in names, -1 for none.
static int id_of(const char *const *names, int count, const char *name) {
    for (int id = 0; id < count; id++)
        if (names[id] && !strcasecmp(names[id], name)) return id;
    return -1;
}

const char *input_action_name(int action) { return name_at(action_names, ACTION_COUNT, action); }
const char *input_key_name(int key) { return name_at(key_names, KEY_COUNT, key); }
const char *input_pad_name(int pad) { return name_at(pad_names, PAD_COUNT, pad); }

int input_key_id(const char *name) {
    int id = id_of(key_names, KEY_COUNT, name);
    return id < 0 ? KEY_NONE : id;
}

int input_pad_id(const char *name) {
    int id = id_of(pad_names, PAD_COUNT, name);
    return id < 0 ? PAD_NONE : id;
}

// ---- layouts ----

// The button each layout has for a letter.
static const uint8_t letter_pads[PAD_LAYOUT_COUNT][4] = {
    [PAD_LAYOUT_NINTENDO] = {[B_A] = PAD_EAST, [B_B] = PAD_SOUTH, [B_X] = PAD_NORTH, [B_Y] = PAD_WEST},
    [PAD_LAYOUT_XBOX] = {[B_A] = PAD_SOUTH, [B_B] = PAD_EAST, [B_X] = PAD_WEST, [B_Y] = PAD_NORTH},
    [PAD_LAYOUT_WESTERN] = {[B_A] = PAD_SOUTH, [B_B] = PAD_EAST, [B_X] = PAD_NORTH, [B_Y] = PAD_WEST},
};

// The button a map entry means in layout.
static int entry_pad(uint8_t entry, int layout) {
    return entry & PAD_LETTER ? letter_pads[layout][entry & 3] : entry;
}

// The entry for a button pressed in layout: a face button by its letter there, any other as itself.
static uint8_t pad_entry(int pad, int layout) {
    for (int letter = B_A; letter <= B_Y; letter++)
        if (letter_pads[layout][letter] == pad) return (uint8_t)(PAD_LETTER | letter);
    return (uint8_t)pad;
}

// ---- lists: the keys or the pad entries of one action ----

static int list_has(const uint8_t *list, int n, int id) { return n && memchr(list, id, (size_t)n) != NULL; }

// Adds id unless it is there. The lists hold distinct ids, so the arrays of ActionBinds always have room.
static void list_add(uint8_t *list, uint8_t *n, int id) {
    if (!list_has(list, *n, id)) list[(*n)++] = (uint8_t)id;
}

static void list_drop(uint8_t *list, uint8_t *n, int id) {
    uint8_t kept = 0;
    for (int i = 0; i < *n; i++)
        if (list[i] != id) list[kept++] = list[i];
    *n = kept;
}

// The same ids in any order.
static int list_same(const uint8_t *a, int na, const uint8_t *b, int nb) {
    int same = na == nb;
    for (int i = 0; i < na && same; i++) same = list_has(b, nb, a[i]);
    return same;
}

// ---- defaults ----

#define ON_KEYS(...) .nkeys = sizeof (uint8_t[]){__VA_ARGS__}, .keys = {__VA_ARGS__}
#define ON_PAD(pad) .npads = 1, .pads = {pad}
#define DEFAULTS {{                                                                                                   \
    /* Moving, and the camera on the arrows next to the mouse. */                                                     \
    [B_SL_UP] = {ON_KEYS(KEY_W)}, [B_SL_LEFT] = {ON_KEYS(KEY_A)},                                                     \
    [B_SL_DOWN] = {ON_KEYS(KEY_S)}, [B_SL_RIGHT] = {ON_KEYS(KEY_D)},                                                  \
    [B_SR_UP] = {ON_KEYS(KEY_UP)}, [B_SR_LEFT] = {ON_KEYS(KEY_LEFT)},                                                 \
    [B_SR_DOWN] = {ON_KEYS(KEY_DOWN)}, [B_SR_RIGHT] = {ON_KEYS(KEY_RIGHT)},                                           \
    /* The mouse fights; each of its actions has a key too, since the menus take the left button for themselves. */   \
    [B_Y] = {ON_KEYS(KEY_MOUSE_L, KEY_T), ON_PAD(PAD_LETTER | B_Y)},                                                  \
    [B_ZL] = {ON_KEYS(KEY_MOUSE_R, KEY_Z), ON_PAD(PAD_ZL)},                                                           \
    [B_ZR] = {ON_KEYS(KEY_F, KEY_X), ON_PAD(PAD_ZR)},                                                                 \
    [B_X] = {ON_KEYS(KEY_SPACE), ON_PAD(PAD_LETTER | B_X)},                                                           \
    [B_B] = {ON_KEYS(KEY_LSHIFT), ON_PAD(PAD_LETTER | B_B)},                                                          \
    [B_A] = {ON_KEYS(KEY_E), ON_PAD(PAD_LETTER | B_A)},                                                               \
    [B_L] = {ON_KEYS(KEY_Q), ON_PAD(PAD_L)},                                                                          \
    [B_R] = {ON_KEYS(KEY_R), ON_PAD(PAD_R)},                                                                          \
    [B_STICK_L] = {ON_KEYS(KEY_LCTRL), ON_PAD(PAD_LSTICK)},                                                           \
    [B_STICK_R] = {ON_KEYS(KEY_C), ON_PAD(PAD_RSTICK)},                                                               \
    [B_LEFT] = {ON_KEYS(KEY_1), ON_PAD(PAD_DPAD_LEFT)},                                                               \
    [B_UP] = {ON_KEYS(KEY_2), ON_PAD(PAD_DPAD_UP)},                                                                   \
    [B_RIGHT] = {ON_KEYS(KEY_3), ON_PAD(PAD_DPAD_RIGHT)},                                                             \
    [B_DOWN] = {ON_KEYS(KEY_4), ON_PAD(PAD_DPAD_DOWN)},                                                               \
    [B_PLUS] = {ON_KEYS(KEY_TAB), ON_PAD(PAD_START)},                                                                 \
    [B_MINUS] = {ON_KEYS(KEY_M), ON_PAD(PAD_BACK)},                                                                   \
    [B_SHAKE] = {ON_KEYS(KEY_G)},                                                                                     \
}}
static const InputMap defaults = DEFAULTS;
InputMap input_map = DEFAULTS;

void input_map_reset(void) { input_map = defaults; }

// ---- bind lines ----

// A piece of a bind line without the blanks around it.
typedef struct { const char *at; int n; } Span;

static Span span_trim(const char *at, const char *end) {
    while (at < end && strchr(" \t\r", *at)) at++;
    while (end > at && strchr(" \t\r", end[-1])) end--;
    return (Span){at, (int)(end - at)};
}

// Copies the piece after a prefix such as "key:" into name. 0 when the prefix is not there; a name too long for any
// table comes out empty, which no table has.
static int span_after(Span s, const char *prefix, char name[32]) {
    int p = (int)strlen(prefix);
    if (s.n < p || strncasecmp(s.at, prefix, (size_t)p)) return 0;
    Span rest = span_trim(s.at + p, s.at + s.n);
    snprintf(name, 32, "%.*s", rest.n < 32 ? rest.n : 0, rest.at);
    return 1;
}

// What a line asks for: the entries it lists and which sides take their defaults first.
typedef struct { ActionBinds named; int default_keys, default_pads, usable; } BindLine;

// Reads one entry into line; 0 when it means nothing for this action.
static int line_entry(BindLine *line, int action, Span s) {
    char name[32];
    if (s.n == 4 && !strncasecmp(s.at, "none", 4)) return 1;
    if (span_after(s, "key:", name)) {
        if (!strcasecmp(name, "default")) return line->default_keys = 1;
        int key = input_key_id(name);
        if (key != KEY_NONE) list_add(line->named.keys, &line->named.nkeys, key);
        return key != KEY_NONE;
    }
    if (action < BUTTONS && span_after(s, "pad:", name)) {
        if (!strcasecmp(name, "default")) return line->default_pads = 1;
        int letter = id_of(letter_names, 4, name), entry = letter >= 0 ? PAD_LETTER | letter : input_pad_id(name);
        if (entry != PAD_NONE) list_add(line->named.pads, &line->named.npads, entry);
        return entry != PAD_NONE;
    }
    return 0;
}

int input_map_bind(const char *button, const char *list) {
    int action = id_of(action_names, ACTION_COUNT, button), refused = 0;
    if (action < 0) {
        rt_log("input: bind: unknown button '%s'", button);
        return 0;
    }
    BindLine line = {0};
    for (const char *at = list, *stop = list + strnlen(list, INPUT_BINDING_TEXT_MAX - 1); at < stop;) {
        const char *comma = memchr(at, ',', (size_t)(stop - at)), *end = comma ? comma : stop;
        Span s = span_trim(at, end);
        at = end + 1;
        if (!s.n) continue;
        if (line_entry(&line, action, s)) {
            line.usable = 1;
        } else {
            refused = 1;
            rt_log("input: bind %s: ignoring '%.*s' (expected pad:<name> or key:<name>; stick directions and SHAKE take keys only)",
                   button, s.n, s.at);
        }
    }
    if (!line.usable) {
        if (refused) rt_log("input: bind %s: no valid entry, keeping the defaults", button);
        return 0;
    }
    // Defaults come first whatever their place in the line: the menu shows an action's first two keys.
    ActionBinds *b = &input_map.of[action];
    const ActionBinds *def = &defaults.of[action];
    b->nkeys = b->npads = 0;
    if (line.default_keys)
        for (int i = 0; i < def->nkeys; i++) list_add(b->keys, &b->nkeys, def->keys[i]);
    if (line.default_pads)
        for (int i = 0; i < def->npads; i++) list_add(b->pads, &b->npads, def->pads[i]);
    for (int i = 0; i < line.named.nkeys; i++) list_add(b->keys, &b->nkeys, line.named.keys[i]);
    for (int i = 0; i < line.named.npads; i++) list_add(b->pads, &b->npads, line.named.pads[i]);
    return 1;
}

void input_map_configure(void) {
    uint8_t claimed[KEY_COUNT] = {0}, from_line[ACTION_COUNT] = {0};
    input_map_reset();
    for (int a = 0; a < ACTION_COUNT; a++) {
        char setting[32];
        snprintf(setting, sizeof setting, "TOTK_BIND_%s", action_names[a]);
        const char *text = cfg_get(setting);
        if (!text || !*text || !input_map_bind(action_names[a], text)) continue;
        rt_log("input: BIND_%s = %s", action_names[a], text);
        from_line[a] = 1;
        for (int i = 0; i < input_map.of[a].nkeys; i++) claimed[input_map.of[a].keys[i]] = 1;
    }
    for (int a = 0; a < ACTION_COUNT; a++)
        for (int key = KEY_NONE + 1; key < KEY_COUNT && !from_line[a]; key++)
            if (claimed[key]) list_drop(input_map.of[a].keys, &input_map.of[a].nkeys, key);
}

// Adds text to the line at out, which holds n bytes; what does not fit is cut off.
static void line_put(char *out, size_t n, const char *kind, const char *name) {
    size_t used = strlen(out);
    snprintf(out + used, n - used, "%s%s%s", used ? ", " : "", kind, name);
}

void input_map_line(const InputMap *m, int action, char *out, size_t n) {
    if (!n) return;
    out[0] = 0;
    const ActionBinds *b = &m->of[action], *def = &defaults.of[action];
    int keys_default = list_same(b->keys, b->nkeys, def->keys, def->nkeys);
    int pads_default = list_same(b->pads, b->npads, def->pads, def->npads);
    if (keys_default && pads_default) return;
    if (keys_default) line_put(out, n, "key:", "default");
    for (int i = 0; i < b->nkeys && !keys_default; i++) line_put(out, n, "key:", key_names[b->keys[i]]);
    if (pads_default && action < BUTTONS) line_put(out, n, "pad:", "default");
    for (int i = 0; i < b->npads && !pads_default; i++)
        line_put(out, n, "pad:", b->pads[i] & PAD_LETTER ? letter_names[b->pads[i] & 3] : pad_names[b->pads[i]]);
    if (!out[0]) line_put(out, n, "", "none");
}

// ---- the menu's edits ----

int input_map_keys_of(const InputMap *m, int action, uint8_t *out, int max) {
    int n = m->of[action].nkeys < max ? m->of[action].nkeys : max;
    memcpy(out, m->of[action].keys, (size_t)n);
    return n;
}

int input_map_pads_of(const InputMap *m, int action, int layout, uint8_t *out, int max) {
    int n = m->of[action].npads < max ? m->of[action].npads : max;
    for (int i = 0; i < n; i++) out[i] = (uint8_t)entry_pad(m->of[action].pads[i], layout);
    return n;
}

int input_map_set_key(InputMap *m, int action, int slot, int key) {
    ActionBinds *b = &m->of[action];
    int loser = -1;
    if (key == KEY_NONE) {
        if (slot < b->nkeys) list_drop(b->keys, &b->nkeys, b->keys[slot]);
        return -1;
    }
    for (int a = 0; a < ACTION_COUNT; a++) {
        if (a == action || !list_has(m->of[a].keys, m->of[a].nkeys, key)) continue;
        list_drop(m->of[a].keys, &m->of[a].nkeys, key);
        loser = a;
    }
    // The key takes the slot's place. If the action had it elsewhere, the earlier of the two places stays.
    ActionBinds old = *b;
    b->nkeys = 0;
    for (int i = 0; i < old.nkeys; i++) list_add(b->keys, &b->nkeys, i == slot ? key : old.keys[i]);
    list_add(b->keys, &b->nkeys, key);
    return loser;
}

int input_map_set_pad(InputMap *m, int action, int layout, int pad) {
    ActionBinds *b = &m->of[action];
    int had = b->npads > 0, loser = -1;
    uint8_t given = b->pads[0];   // what the others get for the button
    b->npads = 0;
    if (pad != PAD_NONE) {
        // "Has the button" is judged in the layout the player sees: there a letter and a plain entry can be the same one.
        for (int a = 0; a < BUTTONS; a++) {
            ActionBinds *o = &m->of[a], was = *o;
            if (a == action) continue;
            int has_given = 0;
            o->npads = 0;
            for (int i = 0; i < was.npads; i++) {
                int p = entry_pad(was.pads[i], layout);
                if (p == pad) continue;
                has_given |= had && p == entry_pad(given, layout);
                list_add(o->pads, &o->npads, was.pads[i]);
            }
            if (o->npads == was.npads) continue;
            if (had && !has_given && entry_pad(given, layout) != pad) list_add(o->pads, &o->npads, given);
            loser = a;
        }
        list_add(b->pads, &b->npads, pad_entry(pad, layout));
    }
    int all_default = 1;
    for (int a = 0; a < BUTTONS; a++) {
        uint8_t now[INPUT_PAD_BINDING_MAX], def[INPUT_PAD_BINDING_MAX];
        int n = input_map_pads_of(m, a, layout, now, INPUT_PAD_BINDING_MAX);
        all_default &= list_same(now, n, def, input_map_pads_of(&defaults, a, layout, def, INPUT_PAD_BINDING_MAX));
    }
    for (int a = 0; a < BUTTONS && all_default; a++) {
        memcpy(m->of[a].pads, defaults.of[a].pads, sizeof m->of[a].pads);
        m->of[a].npads = defaults.of[a].npads;
    }
    return loser;
}

// ---- what is pressed ----

int input_map_held(const uint8_t down[KEY_COUNT], int action) {
    const ActionBinds *b = &input_map.of[action];
    for (int i = 0; i < b->nkeys; i++)
        if (down[b->keys[i]]) return 1;
    return 0;
}

uint64_t input_map_buttons(const uint8_t down[KEY_COUNT]) {
    uint64_t pressed = 0;
    for (int a = 0; a < BUTTONS; a++) pressed |= (uint64_t)input_map_held(down, a) << a;
    return pressed;
}

uint64_t input_map_pad_buttons(const uint8_t down[PAD_COUNT], int layout) {
    uint64_t pressed = 0;
    for (int a = 0; a < BUTTONS; a++)
        for (int i = 0; i < input_map.of[a].npads; i++)
            if (down[entry_pad(input_map.of[a].pads[i], layout)]) pressed |= 1ull << a;
    return pressed;
}

void input_map_stick(const uint8_t down[KEY_COUNT], int stick, int32_t out[2]) {
    int left = stick ? B_SR_LEFT : B_SL_LEFT;   // up, right and down follow it
    int x = input_map_held(down, left + 2) - input_map_held(down, left);
    int y = input_map_held(down, left + 1) - input_map_held(down, left + 3);
    int push = x && y ? FULL_DIAGONAL : FULL;
    out[0] = x * push;
    out[1] = y * push;
}

// ---- settings ----

static int is(const char *setting, const char *value) { return setting && !strcasecmp(setting, value); }

int input_pad_layout_pick(const char *setting, int east_labelled_a) {
    if (is(setting, "nintendo") || is(setting, "xbox_prompts")) return PAD_LAYOUT_NINTENDO;
    if (is(setting, "western")) return PAD_LAYOUT_WESTERN;
    if (is(setting, "xbox")) return PAD_LAYOUT_XBOX;
    return east_labelled_a ? PAD_LAYOUT_NINTENDO : PAD_LAYOUT_XBOX;
}

int input_pad_background_pick(const char *setting, int under_steam) {
    if (is(setting, "0") || is(setting, "1")) return setting[0] == '1';
    return !under_steam;
}

int input_prompts_pick(const char *prompts, const char *pad_layout) {
    if (!prompts || !*prompts) return is(pad_layout, "xbox_prompts") ? PROMPTS_XBOX : PROMPTS_NINTENDO;
    if (is(prompts, "xbox")) return PROMPTS_XBOX;
    if (is(prompts, "playstation") || is(prompts, "ps")) return PROMPTS_PLAYSTATION;
    return is(prompts, "pc") ? PROMPTS_PC : PROMPTS_NINTENDO;
}

const char *input_prompts_folder(int prompts, const char *pad_layout) {
    static const char *const xbox[PAD_LAYOUT_COUNT] = {
        [PAD_LAYOUT_NINTENDO] = "romfs-patches-xbox",
        [PAD_LAYOUT_XBOX] = "romfs-patches-xbox-label",
        [PAD_LAYOUT_WESTERN] = "romfs-patches-xbox-western"};
    static const char *const playstation[PAD_LAYOUT_COUNT] = {
        [PAD_LAYOUT_NINTENDO] = "romfs-patches-playstation",
        [PAD_LAYOUT_XBOX] = "romfs-patches-playstation-xbox",
        [PAD_LAYOUT_WESTERN] = "romfs-patches-playstation-western"};
    int layout = input_pad_layout_pick(pad_layout, 0);
    switch (prompts) {
    case PROMPTS_XBOX: return xbox[layout];
    case PROMPTS_PLAYSTATION: return playstation[layout];
    case PROMPTS_PC: return "romfs-patches-pc";   // keys, whatever the pad
    default: return NULL;
    }
}

// ---- sticks ----

static double length(double x, double y) { return sqrt(x * x + y * y); }

void input_mouse_stick(int32_t dx, int32_t dy, double dt_s, float sens, int32_t out[2]) {
    out[0] = out[1] = 0;
    if (!(dt_s > 0 && sens > 0)) return;
    double full = MOUSE_FULL_COUNTS / sens * dt_s;   // counts in this time that push all the way
    double travel = length(dx, dy);
    if (travel > full) full = travel;                // faster: the direction stays, the push ends at the circle
    out[0] = (int32_t)lrint(FULL * dx / full);
    out[1] = (int32_t)lrint(FULL * -(double)dy / full);
}

void input_pad_stick(int32_t x, int32_t y, float dead, int32_t out[2]) {
    double raw = length(x, y) / FULL, push = raw < 1 ? raw : 1;
    out[0] = out[1] = 0;
    if (raw <= dead) return;
    double scale = (push - dead) / (1 - dead) / raw;   // from the raw length to the wanted one, 0 at the zone's edge
    for (int axis = 0; axis < 2; axis++) {
        double v = (axis ? y : x) * scale;
        out[axis] = (int32_t)lrint(v < -FULL ? -FULL : v > FULL ? FULL : v);
    }
}

float input_pad_deadzone(int stick) {
    const char *own = stick ? "TOTK_RSTICK_DEADZONE" : "TOTK_LSTICK_DEADZONE", *value = cfg_get(own);
    double percent = cfg_double(value && *value ? own : "TOTK_STICK_DEADZONE");
    return (float)fmin(fmax(percent, 0), 50) / 100.f;
}

double input_stick_percent(int32_t x, int32_t y) { return length(x, y) * 100 / FULL; }

// ---- two buttons together ----

// Two buttons pressed together mean something to the port, not to the game. *held is the caller's memory: set in the
// poll in which both are down, for which this returns 1, and kept until both are up again. While it is set the game sees
// neither, so letting go of one first does not press the other. One of them alone goes to the game as always.
static int pair_pressed(int *held, uint64_t *buttons, int one, int other) {
    uint64_t both = 1ull << one | 1ull << other, down = *buttons & both;
    int pressed = !*held && down == both;
    *held = pressed || (*held && down);
    if (*held) *buttons &= ~both;
    return pressed;
}

// Minus and Plus: the menu. While it is open the game gets an untouched pad.
int input_menu_gate(int *held, int menu_open, uint64_t *buttons, int32_t sticks[4]) {
    int pressed = pair_pressed(held, buttons, B_MINUS, B_PLUS);
    if (menu_open) {
        *buttons = 0;
        memset(sticks, 0, 4 * sizeof sticks[0]);
    }
    return pressed;
}

// Both stick clicks: the next stage of the performance overlay, F10 for players without a keyboard.
int input_overlay_gate(int *held, uint64_t *buttons) { return pair_pressed(held, buttons, B_STICK_L, B_STICK_R); }
