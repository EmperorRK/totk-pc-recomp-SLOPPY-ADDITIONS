// A table of open things (RomFS files, host files, folder listings), named by their slot. The game may close a handle on
// one thread while another still reads through it: a slot in use is counted, and removing it waits for the last user,
// so a file is never closed under a read.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "platform/platform.h"

typedef struct { uint32_t state, next; } FsSlot;   // state: FS_SLOT_OPEN and the number of users
typedef struct {
    FsSlot *slot;
    char *items;
    size_t item_size;
    uint32_t n, fresh;          // the slots, and how many of them were ever taken
    uint32_t first, last;       // the freed ones, the longest free first: index + 1, 0 for none
    PlatMutex lock;             // the free list, and waiting in fs_table_remove
    PlatCond idle;
} FsTable;

// A static table `name` of `count` things of a type.
#define FS_TABLE(name, type, count) \
    static type name##_items[count]; \
    static FsSlot name##_slots[count]; \
    static FsTable name = {name##_slots, (char *)name##_items, sizeof(type), count, 0, 0, 0, PLAT_MUTEX_INIT, PLAT_COND_INIT}

// Copies *item into a free slot and returns the slot; -1 when all are taken. A freed slot is the last to be taken again,
// so a handle used after its close is recognised for as long as possible.
int64_t fs_table_add(FsTable *t, const void *item);
// The item of a slot, which stays open until fs_table_done; NULL when nothing is open there. Any number of threads may
// hold the same one.
void *fs_table_use(FsTable *t, uint64_t slot);
void fs_table_done(FsTable *t, uint64_t slot);
// Closes a slot: from now on nobody can start using it. Waits for those who do, then moves the item to *item, 1; 0 when
// nothing is open there. Of several threads closing one slot, one gets the item. Never between use and done of the
// same slot on one thread.
int fs_table_remove(FsTable *t, uint64_t slot, void *item);
