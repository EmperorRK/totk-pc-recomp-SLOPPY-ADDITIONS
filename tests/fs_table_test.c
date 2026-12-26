// The table of open files (runtime/fs_table.c): in order on one thread, then many threads that open, use and close the
// same slots at random. Each open thing here is a malloc'd block that says whether it is still open.
#include "fs_table.h"

#include "files_test.h"

typedef struct { volatile uint32_t *life; uint64_t tag; char pad[13]; } Item;
enum { OPEN = 0x4f50454e, SHUT = 0x53485554, SLOTS = 24, THREADS = 12, ROUNDS = 25000, KEPT = 4096 };
FS_TABLE(small, Item, 3);
FS_TABLE(busy, Item, SLOTS);

static volatile uint32_t lives[KEPT];

static void in_order(void) {
    Item in[4], out;
    memset(in, 0, sizeof in);
    for (int i = 0; i < 4; i++) in[i].tag = 100u + (unsigned)i;
    CHECK(!fs_table_use(&small, 0) && !fs_table_remove(&small, 0, &out), "nothing is open at first");
    for (int i = 0; i < 3; i++) CHECK(fs_table_add(&small, &in[i]) == i, "slot %d", i);
    CHECK(fs_table_add(&small, &in[3]) == -1, "a full table");
    for (unsigned i = 0; i < 3; i++) {
        Item *u = fs_table_use(&small, i), *again = fs_table_use(&small, i);
        CHECK(u && u == again && u->tag == 100 + i, "two uses of slot %u", i);
        fs_table_done(&small, i), fs_table_done(&small, i);
    }
    static FsSlot beyond[2];   // a table of one, and what lies behind it
    static Item two[2];
    static FsTable t1 = {beyond, (char *)two, sizeof(Item), 1, 0, 0, 0, PLAT_MUTEX_INIT, PLAT_COND_INIT};
    beyond[1].state = 0x80000000u;
    CHECK(!fs_table_use(&t1, 1) && !fs_table_remove(&t1, 1, &out) && beyond[1].state == 0x80000000u, "one past the end");
    CHECK(!fs_table_use(&small, 3) && !fs_table_use(&small, ~0ull) && !fs_table_remove(&small, 3, &out), "past the end");
    CHECK(fs_table_remove(&small, 1, &out) && out.tag == 101 && !fs_table_remove(&small, 1, &out), "closed once");
    CHECK(!fs_table_use(&small, 1) && fs_table_use(&small, 2), "only the one closed is closed");
    fs_table_done(&small, 2);
    CHECK(fs_table_remove(&small, 0, &out) && out.tag == 100, "another");
    CHECK(fs_table_add(&small, &in[3]) == 1 && fs_table_add(&small, &in[2]) == 0 && fs_table_add(&small, &in[2]) == -1,
          "the slot closed first is the first taken again");
    for (unsigned i = 0; i < 3; i++) CHECK(fs_table_remove(&small, i, &out) && out.tag == (i == 1 ? 103u : 102u), "the end, %u", i);
    // after an empty list, and past the first round, the order still holds
    for (int k = 0; k < 7; k++) {
        CHECK(fs_table_add(&small, &in[0]) == k % 3, "round %d", k);
        CHECK(fs_table_remove(&small, (uint64_t)(k % 3), &out), "round %d", k);
    }
}

static volatile int32_t opens, closes, uses, misses, running;
static int64_t work(uint64_t *s) {   // a little time inside a use, sometimes a step aside for another thread
    int64_t x = 0;
    for (uint32_t k = t_rand(s) % 60; k--;) x += t_rand(s) & 1;
    if (t_rand(s) % 256 == 0) plat_sleep_ns(1000);
    return x;
}

static void mixed(void *arg) {
    uint64_t s = (uint64_t)(uintptr_t)arg * 0x9E3779B97F4A7C15ull;
    for (int r = 0; r < ROUNDS; r++) {
        uint64_t slot = t_rand(&s) % SLOTS;
        uint32_t what = t_rand(&s) % 16;
        if (what < 3) {
            uint32_t id = (uint32_t)plat_inc32(&opens) - 1;
            Item it = {&lives[id % KEPT], id, {0}};
            uint32_t *mark = malloc(4);
            *mark = OPEN, it.life = mark;
            memcpy(it.pad, &id, 4);
            if (fs_table_add(&busy, &it) < 0) free(mark), plat_inc32(&closes);
        } else if (what < 6) {
            Item it;
            if (!fs_table_remove(&busy, slot, &it)) continue;
            CHECK(*it.life == OPEN && !memcmp(it.pad, &it.tag, 4), "closed twice, or half an item");
            *it.life = SHUT, free((void *)it.life);
            plat_inc32(&closes);
        } else {
            Item *u = fs_table_use(&busy, slot);
            if (!u) { plat_inc32(&misses); continue; }
            volatile uint32_t *life = u->life;
            uint64_t tag = u->tag;
            CHECK(*life == OPEN, "in use, yet closed before");
            work(&s);
            CHECK(*life == OPEN && u->life == life && u->tag == tag && !memcmp(u->pad, &tag, 4), "closed or changed while in use");
            fs_table_done(&busy, slot);
            plat_inc32(&uses);
        }
    }
}

// One slot, one user that stays, two closers: both wait for the user or lose, and one of them gets the item.
static volatile int32_t stage, won;
FS_TABLE(one, Item, 1);
static void closer(void *arg) {
    (void)arg;
    Item it;
    plat_inc32(&running);
    if (fs_table_remove(&one, 0, &it)) {
        CHECK(plat_cas32(&stage, 0, 0) == 1, "the close came back while the file was in use");
        plat_inc32(&won);
    }
}

int main(void) {
    in_order();
    for (int k = 0; k < 20; k++) {
        Item it = {0};
        stage = won = running = 0;
        fs_table_add(&one, &it);
        fs_table_use(&one, 0);
        PlatThread *a = plat_thread_new(closer, NULL, "close"), *b = plat_thread_new(closer, NULL, "close");
        while (plat_cas32(&running, 0, 0) < 2) plat_sleep_ns(1000);
        plat_sleep_ns(3000000);
        CHECK(!fs_table_use(&one, 0), "a slot being closed takes no new user");
        CHECK(fs_table_add(&one, &it) < 0, "nor is it free yet");
        plat_xchg32(&stage, 1);
        fs_table_done(&one, 0);
        CHECK(plat_thread_join_ns(a, 5000000000ull) && plat_thread_join_ns(b, 5000000000ull), "a close that never wakes");
        CHECK(won == 1, "%d closes of one handle", won);
    }
    PlatThread *t[THREADS];
    for (int i = 0; i < THREADS; i++) t[i] = plat_thread_new(mixed, (void *)(uintptr_t)(i + 1), "mixed");
    for (int i = 0; i < THREADS; i++) CHECK(plat_thread_join_ns(t[i], 60000000000ull), "a thread hangs");
    int left = 0;
    Item it;
    for (unsigned i = 0; i < SLOTS; i++) left += fs_table_remove(&busy, i, &it);
    CHECK(opens - closes == left && uses > ROUNDS && misses > 100, "%d opened, %d closed, %d left, %d uses", opens, closes, left, uses);
    for (unsigned i = 0; i < SLOTS; i++) CHECK(!(busy_slots[i].state), "a count left on slot %u", i);
    return t_result("open files");
}
