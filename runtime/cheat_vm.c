// The machine that runs data cheats (cheat_vm.h): instructions 0 to A and C0 to C3 of the cheat format. The format's
// others (C4, and FF for debugging) it refuses.
//
// It has 16 registers of 64 bits and 16 places to save them, all 0 when a program begins, and 256 static registers that
// all programs share and that stay: programs load 0x00 to 0x7F and store 0x80 to 0xFF. An address is 40 bits, counted
// from a region (main, the heap, the alias or the address space region) or from a register.
//
// The game's memory lies at its own addresses in this process, so a program's mistake must not end the game: a read or
// write goes ahead only where the guest itself could make it, or anywhere in main (image_write.h).
//
// The first word of an instruction is written in digits, d[0] the highest, and each case below shows it that way.
#include "cheat_vm.h"

#include <stdio.h>
#include <string.h>

#include "host.h"
#include "image_write.h"

enum { STEPS_MAX = 1 << 20 };   // a program that loops for ever ends here, for this frame

typedef struct {
    int code;              // 0x0 to 0xF, or 0xC0 to 0xCF
    int len;               // words; 0: cut short
    int width;             // bytes of memory or of the result
    uint8_t d[8];
    uint64_t at, value;    // the address and the number that follow the first word, 0 without
} Ins;

static uint64_t static_reg[256];
static uint64_t main_at, main_size;

void cheat_vm_main(uint64_t base, uint64_t size) { main_at = base, main_size = size; }

// ---- instructions
static Ins decode(const uint32_t *w, int left) {
    Ins in = {.len = 1};
    int address = 0, number = 0;   // which follow; number: its words
    for (int i = 0; i < 8; i++) in.d[i] = w[0] >> (28 - 4 * i) & 0xF;
    in.code = in.d[0] == 0xC ? 0xC0 | in.d[1] : in.d[0];
    in.width = in.code == 0xC0 ? in.d[2] : in.d[1];
    int two = in.width == 8 ? 2 : 1;
    switch (in.code) {
    case 0: case 1: address = 1, number = two; break;
    case 3: number = in.d[1] == 0; break;
    case 4: case 6: number = 2; break;
    case 5: address = 1; break;
    case 7: number = 1; break;
    case 9: number = in.d[5] ? two : 0; break;
    case 0xA: address = in.d[5] == 2 || in.d[5] == 4 || in.d[5] == 5; break;
    case 0xC0: address = in.d[5] == 0 || in.d[5] == 2, number = in.d[5] == 4 ? two : 0; break;
    default: break;
    }
    in.len += address + number;
    if (in.len > left) {
        in.len = 0;
        return in;
    }
    // The top 8 bits of an address stand in the first word; A and C0 have room for 4
    if (address) in.at = (uint64_t)(w[0] & (in.code == 0xA || in.code == 0xC0 ? 0xF : 0xFF)) << 32 | w[1];
    if (number == 1) in.value = w[1 + address];
    if (number == 2) in.value = (uint64_t)w[1 + address] << 32 | w[2 + address];
    return in;
}

int cheat_vm_length(const uint32_t *w, int left) { return decode(w, left).len; }

// What is wrong with an instruction; NULL when it can run
static const char *fault(const Ins *in) {
    int code = in->code;
    if ((code > 0xA && code < 0xC0) || code > 0xC3 || (code == 5 && in->d[4] > 1) ||
        ((code == 0xA || code == 0xC0) && in->d[5] > 5))
        return "is not supported";
    int sized = code < 2 || (code > 4 && code < 8) || code == 9 || code == 0xA || code == 0xC0;
    return sized && (in->width > 8 || __builtin_popcount((unsigned)in->width) != 1) ? "has a bad width" : NULL;
}

int cheat_vm_refuses(const uint32_t *w, char *why, int n) {
    Ins in = decode(w, 0);
    const char *what = fault(&in);
    if (what) snprintf(why, (size_t)n, "opcode %08X %s", w[0], what);
    return what != NULL;
}

// ---- memory
static uint64_t region(int which) {
    const RtGuestLayout *l = mem_layout();
    const uint64_t at[] = {main_at, l->heap.base, l->alias.base, l->aslr.base};
    return which < 4 ? at[which] : 0;
}

static int in_main(uint64_t at, int width) {
    uint64_t off = at - main_at;   // compared like this, an address near the end of all addresses does not pass
    return off < main_size && main_size - off >= (uint64_t)width;
}

// Whether the guest may use this memory; wanted: 1 to read it, 2 to write it
static int allowed(uint64_t at, int width, uint32_t wanted) {
    RtMemoryInfo m;
    if (in_main(at, width)) return 1;
    return !mem_query(at, &m) && m.state && (m.perm & wanted) == wanted && m.base + m.size - at >= (uint64_t)width;
}

static int load(uint64_t at, int width, uint64_t *v) {
    if (!at || !allowed(at, width, 1)) return 0;
    *v = 0;
    memcpy(v, (const void *)(uintptr_t)at, (size_t)width);
    return 1;
}

static void store(uint64_t at, int width, uint64_t v) {
    uint64_t now;
    // Most cheats hold a value that is there already: then no page is opened, and none is marked as written
    if (!load(at, width, &now) || !memcmp(&now, &v, (size_t)width)) return;
    ImageStretch unknown = {0};
    if (in_main(at, width)) image_write(&unknown, main_at + main_size, at, &v, (uint64_t)width);
    else if (allowed(at, width, 2)) memcpy((void *)(uintptr_t)at, &v, (size_t)width);
}

// ---- numbers
static uint64_t cut(uint64_t v, int width) { return width < 8 ? v & ((1ull << 8 * width) - 1) : v; }

static uint64_t calc(int op, uint64_t a, uint64_t b) {
    switch (op) {
    case 0: return a + b;
    case 1: return a - b;
    case 2: return a * b;
    case 3: return b > 63 ? 0 : a << b;
    case 4: return b > 63 ? 0 : a >> b;
    case 5: return a & b;
    case 6: return a | b;
    case 7: return ~a;
    case 8: return a ^ b;
    default: return a;
    }
}

static int holds(uint64_t a, int cond, uint64_t b) {
    static const uint8_t is[] = {0, 4, 6, 1, 3, 2, 5};   // by cond, whether it holds for: 1 less, 2 equal, 4 more
    return cond < 7 && is[cond] & (a < b ? 1 : a == b ? 2 : 4);
}

// ---- programs
// Whether an instruction opens a block that 20000000 ends
static int opens(const Ins *in) { return in->code == 1 || in->code == 8 || in->code == 0xC0; }

// The place to go on at when the block whose inside begins at i is not to run: behind its end, or, with at_else, behind
// its 21000000. Whole instructions are passed over, as a number in one may look like an end.
static int behind(const uint32_t *w, int n, int i, int at_else) {
    for (int inner = 0; i < n;) {
        Ins in = decode(w + i, n - i);
        if (!in.len) break;
        i += in.len;
        if (opens(&in)) inner++;
        else if (in.code != 2) continue;
        else if (in.d[1] == 1) { if (!inner && at_else) return i; }
        else if (!inner--) return i;
    }
    return n;
}

// The register of a saved or loaded pair, by the digit that says what to do
static void save_or_load(int what, uint64_t *reg, uint64_t *saved) {
    switch (what) {
    case 1: *saved = *reg; break;
    case 2: *saved = 0; break;
    case 3: *reg = 0; break;
    default: *reg = *saved; break;
    }
}

void cheat_vm_run(const uint32_t *w, int n, uint64_t buttons) {
    uint64_t r[16] = {0}, saved[16] = {0}, v;
    int loop[16] = {0};
    for (int i = 0, steps = 0; i < n && steps < STEPS_MAX; steps++) {
        Ins in = decode(w + i, n - i);
        const uint8_t *d = in.d;
        if (!in.len || fault(&in)) return;
        i += in.len;
        int runs = 1;   // for the ones that open a block: whether it runs
        switch (in.code) {
        case 0:     // 0 width region reg 0 0 A A, A, V: [region + reg + A] = V
            store(region(d[2]) + in.at + r[d[3]], in.width, in.value);
            break;
        case 1:     // 1 width region cond 0 0 A A, A, V: if [region + A] cond V
            runs = load(region(d[2]) + in.at, in.width, &v) && holds(v, d[3], in.value);
            break;
        case 2:     // 20000000: end; 21000000: else, reached when the block above it ran
            if (d[1] == 1) i = behind(w, n, i, 0);
            break;
        case 3:     // 300 reg 0000, N: reg = N, loop; 310 reg 0000: reg less one, back unless it is 0
            if (d[1] == 0) r[d[3]] = in.value, loop[d[3]] = i;
            else if (r[d[3]] && --r[d[3]]) i = loop[d[3]];
            break;
        case 4:     // 400 reg 0000, V, V
            r[d[3]] = in.value;
            break;
        case 5:     // 5 width region reg from 0 A A, A: reg = [region + A], or of itself: [reg + A]
            if (!load((d[4] ? r[d[3]] : region(d[2])) + in.at, in.width, &r[d[3]])) return;   // a chain that leads nowhere
            break;
        case 6:     // 6 width 0 reg step plus other 0, V, V: [reg (+ other)] = V, then reg moves on by width
            store(r[d[3]] + (d[5] ? r[d[6]] : 0), in.width, in.value);
            if (d[4]) r[d[3]] += (uint64_t)in.width;
            break;
        case 7:     // 7 width 0 reg op 000, V: reg = reg op V
            r[d[3]] = cut(calc(d[4], r[d[3]], in.value), in.width);
            break;
        case 8: {   // 8 and a mask of 28 bits: if these buttons are held
            uint64_t mask = w[i - 1] & 0x0FFFFFFF;
            runs = (buttons & mask) == mask;
            break;
        }
        case 9:     // 9 width op reg a number b 0 (, V): reg = a op b, or a op V
            r[d[3]] = cut(calc(d[2], r[d[4]], d[5] ? in.value : r[d[6]]), in.width);
            break;
        case 0xA: { // A width from reg step how x A (, A): [reg and others, by how] = from, then reg moves on by width
            uint64_t base = d[5] < 3 ? r[d[3]] : region(d[6]) + (d[5] == 4 ? 0 : r[d[3]]);
            store(base + (d[5] == 1 ? r[d[6]] : in.at), in.width, r[d[2]]);
            if (d[4]) r[d[3]] += (uint64_t)in.width;
            break;
        }
        case 0xC0: {   // C0 width cond a what x y (, A or V): if a cond b, both cut to width. b by what: [region x + A],
                       // [region x + reg y], [reg x + A], [reg x + reg y], V, reg x
            uint64_t b = d[5] == 4 ? in.value : r[d[6]];
            if (d[5] < 4) {
                uint64_t at = (d[5] < 2 ? region(d[6]) : r[d[6]]) + (d[5] & 1 ? r[d[7]] : in.at);
                if (!load(at, in.width, &b)) b = 0;
            }
            runs = holds(cut(r[d[4]], in.width), d[3], cut(b, in.width));
            break;
        }
        case 0xC1:  // C10 to 0 from what 0: a register and a saved one, of different numbers
            if (d[6] == 1 || d[6] == 2) save_or_load(d[6], &r[d[5]], &saved[d[3]]);
            else save_or_load(d[6], &r[d[3]], &saved[d[5]]);
            break;
        case 0xC2:  // C2 what 0 and a mask of 16 registers
            for (int k = 0; k < 16; k++)
                if (w[i - 1] >> k & 1) save_or_load(d[2], &r[k], &saved[k]);
            break;
        case 0xC3: {   // C3000 S S reg: a static register, loaded below 0x80 and stored from there on
            int s = d[5] << 4 | d[6];
            if (s < 0x80) r[d[7]] = static_reg[s];
            else static_reg[s] = r[d[7]];
            break;
        }
        default: return;
        }
        if (!runs) i = behind(w, n, i, 1);
    }
}
