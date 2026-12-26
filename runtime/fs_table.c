// Open files and folders by slot (fs_table.h). Using a slot takes no lock: a user adds itself to the state first and
// looks for the open bit second, a remover clears the bit first and looks for users second, so one of them sees the other.
#include "fs_table.h"

#include <string.h>

#define FS_SLOT_OPEN 0x80000000u

static void *item_at(const FsTable *t, uint64_t slot) { return t->items + slot * t->item_size; }

int64_t fs_table_add(FsTable *t, const void *item) {
    plat_mutex_lock(&t->lock);
    uint32_t s;
    if (t->fresh < t->n) {
        s = t->fresh++;
    } else if (t->first) {
        s = t->first - 1;
        t->first = t->slot[s].next;
        if (!t->first) t->last = 0;
    } else {
        plat_mutex_unlock(&t->lock);
        return -1;
    }
    plat_mutex_unlock(&t->lock);
    memcpy(item_at(t, s), item, t->item_size);
    // or, not a store: a late fs_table_use of the slot's last handle may be counted at this moment
    __atomic_fetch_or(&t->slot[s].state, FS_SLOT_OPEN, __ATOMIC_SEQ_CST);
    return s;
}

void fs_table_done(FsTable *t, uint64_t slot) {
    // the last user of a closed slot wakes its remover; the lock keeps that from falling between its look and its wait
    if (__atomic_sub_fetch(&t->slot[slot].state, 1, __ATOMIC_SEQ_CST) == 0) {
        plat_mutex_lock(&t->lock);
        plat_cond_broadcast(&t->idle);
        plat_mutex_unlock(&t->lock);
    }
}

void *fs_table_use(FsTable *t, uint64_t slot) {
    if (slot >= t->n) return NULL;
    if (__atomic_fetch_add(&t->slot[slot].state, 1, __ATOMIC_SEQ_CST) & FS_SLOT_OPEN) return item_at(t, slot);
    fs_table_done(t, slot);
    return NULL;
}

int fs_table_remove(FsTable *t, uint64_t slot, void *item) {
    if (slot >= t->n) return 0;
    if (!(__atomic_fetch_and(&t->slot[slot].state, ~FS_SLOT_OPEN, __ATOMIC_SEQ_CST) & FS_SLOT_OPEN)) return 0;
    plat_mutex_lock(&t->lock);
    while (__atomic_load_n(&t->slot[slot].state, __ATOMIC_SEQ_CST)) plat_cond_wait(&t->idle, &t->lock);
    memcpy(item, item_at(t, slot), t->item_size);
    t->slot[slot].next = 0;
    if (t->last) t->slot[t->last - 1].next = (uint32_t)slot + 1;
    else t->first = (uint32_t)slot + 1;
    t->last = (uint32_t)slot + 1;
    plat_mutex_unlock(&t->lock);
    return 1;
}
