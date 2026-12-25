// Command buffers and recordings: memory, Begin and End, calls of one recording in another, and the submit's part.
// nvn_recording.h describes the pieces, nvn_cmd.c records the commands themselves.
//
// A handle is good until the game adds the control memory it was recorded with to a command buffer again; the console
// keeps its handles there. The recording itself lives on while something else still needs it, which its reference count
// says: the control memory (1), every OP_CALL that names it (1 each) and every submission waiting for a replay on
// another thread (1 each).
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "nvn_call.h"
#include "nvn_recording.h"
#include "platform/platform.h"

#define CMD_MAGIC MAGIC('C', 'M', 'D', 'B')
enum {
    EDGE = sizeof(op_hdr),           // OP_BEGIN or OP_END
    CALL_LIMIT = 4,                  // how deep calls may nest; a replay stops at 8 (vk_exec.c CALL_DEPTH)
    CALL_MIN = 256,                  // bytes of records from which a call beats a copy
    HAND_MIN = 32 << 10,             // bytes of records from which giving the block away beats a copy
    HAND_MAX = 4 << 20,              // the largest block a command buffer is likely to need again
    CONTROL_PER_RECORDING = 64,      // control memory used, as reported: by a recording, by a called one
    CONTROL_PER_CALL = 24,
    TELL_EVERY = 7200                // submissions between two lines in the log
};

static uint64_t submits;
uint64_t nvn_submit_count(void) { return __atomic_load_n(&submits, __ATOMIC_RELAXED); }

static _Alignas(64) nvn_rec_counts counts;       // alone in its cache line, as every thread that records reads what is around it
#define COUNT(what) __atomic_fetch_add(&counts.what, 1, __ATOMIC_RELAXED)
void nvn_rec_stats(nvn_rec_counts *out) { *out = counts; }

// ---- how recordings are passed on (TOTK_REC_COPY, or its halves TOTK_MAINCOPY and TOTK_ENDHAND)
// by_ref: a call records the callee's handle instead of its records. hand_over: EndRecording gives the block away
// instead of copying it. Each 0, 1 or 2 (in the B blocks of an A/B run). The check keeps a hash of every recording and
// compares it at each later use: records must not change once EndRecording returned.
static int by_ref, hand_over, tell, ways_read;
int nvn_rec_checking;
static void read_ways(void) {
    const char *call = cfg_get("TOTK_MAINCOPY"), *end = cfg_get("TOTK_ENDHAND");
    int check_call = call && !strcmp(call, "check"), check_end = end && !strcmp(end, "check");
    by_ref = check_call ? 1 : rt_knob("MAINCOPY", "0");
    hand_over = check_end ? 1 : rt_knob("ENDHAND", "0");
    nvn_rec_checking = check_call || check_end;
    tell = nvn_rec_checking || cfg_is_set("TOTK_MAINCOPY") || cfg_is_set("TOTK_ENDHAND");
    rt_log("nvn: recordings (TOTK_REC_COPY): calls by reference %d, blocks handed over %d%s", by_ref, hand_over,
           nvn_rec_checking ? ", checked at every use" : "");
    __atomic_store_n(&ways_read, 1, __ATOMIC_RELEASE);
}
static inline void need_ways(void) {
    if (__builtin_expect(!__atomic_load_n(&ways_read, __ATOMIC_ACQUIRE), 0)) read_ways();
}
void nvn_rec_force(int refs, int hand, int check) {
    by_ref = refs;
    hand_over = hand;
    tell = 1;
    nvn_rec_checking = check;
    __atomic_store_n(&ways_read, 1, __ATOMIC_RELEASE);
}

static uint64_t held_replay;                     // probes: 1 + the submission the replay seems to have stopped at
void nvn_rec_hold_replay(int on) { held_replay = on ? gfx_replayed_submits() + 1 : 0; }
static uint64_t replayed(void) { return held_replay ? held_replay - 1 : gfx_replayed_submits(); }

// ---- marks
static inline void *marked(Recording *r, uint32_t mark) { return recording_records(r) + (mark & ~(uint32_t)MARK_KIND); }
static inline Recording *callee_at(const void *record) { return recording_of(((const p_jump *)((const op_hdr *)record + 1))->target); }

// One more reference to all that marks in the records at base name.
static void share_marked(const uint8_t *base, const uint32_t *marks, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        const void *at = base + (marks[i] & ~(uint32_t)MARK_KIND);
        uint32_t kind = marks[i] & MARK_KIND;
        if (kind == MARK_PIN) pin_share(*(const tex_t *const *)at);
        else if (kind == MARK_CALL) __atomic_fetch_add(&callee_at(at)->refs, 1, __ATOMIC_RELAXED);
    }
}
static void recording_drop(Recording *r);
static void drop_marked(const uint8_t *base, const uint32_t *marks, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        const void *at = base + (marks[i] & ~(uint32_t)MARK_KIND);
        uint32_t kind = marks[i] & MARK_KIND;
        if (kind == MARK_PIN) pin_drop(*(const tex_t *const *)at);
        else if (kind == MARK_CALL) recording_drop(callee_at(at));
    }
}

// ---- the check
static uint64_t hash_words(uint64_t h, const uint8_t *p, size_t bytes) {
    for (size_t i = 0; i < bytes; i += 8) {
        uint64_t w;
        memcpy(&w, p + i, 8);
        h = (h ^ w) * 0xd6e8feb86659fd93ull;
        h ^= h >> 32;
    }
    return h;
}
// Every byte except the handles of deferred binds, which each submit writes anew.
static uint64_t hash_of(Recording *r) {
    const uint8_t *records = recording_records(r);
    uint64_t h = r->bytes, at = 0;
    for (uint32_t i = 0; i < r->nmarks; i++) {
        if ((r->marks[i] & MARK_KIND) != MARK_DEFERRED) continue;
        uint64_t record = r->marks[i] & ~(uint32_t)MARK_KIND;
        h = hash_words(h, records + at, record + EDGE + offsetof(p_bind_handles, h) - at);
        at = record + ((const op_hdr *)(const void *)(records + record))->size;
    }
    return hash_words(h, records + at, r->bytes - at) | 1;
}
static void check(Recording *r, const char *when) {
    if (r->state == RECORDING_LIVE && !r->hash) return;   // recorded before the check was switched on
    COUNT(checks);
    uint64_t h = 0;
    const char *wrong = r->state == RECORDING_GONE ? "was freed" : r->state != RECORDING_LIVE ? "is damaged"
                      : !r->refs ? "has no references" : (h = hash_of(r)) != r->hash ? "changed" : NULL;
    if (!wrong || COUNT(mismatches) >= 8) return;
    rt_log("nvn: recording check: %p (%llu bytes, %u references) %s, seen at its %s: hash %#llx, was %#llx",
           (void *)(r + 1), (unsigned long long)r->bytes, r->refs, wrong, when, (unsigned long long)h,
           (unsigned long long)r->hash);
}
void nvn_rec_check(uint64_t handle) { check(recording_of(handle), "replay"); }

// With the check on, freed recordings wait here before their memory is used again, so that a late reader finds them
// marked as gone. The check reads them once more on their way out: a late writer shows as well.
enum { WARD = 256 };
static void to_ward(Recording *r) {
    static PlatMutex lock = PLAT_MUTEX_INIT;
    static Recording *ward[WARD];
    static uint32_t in, out;
    static uint64_t bytes;
    plat_mutex_lock(&lock);
    ward[in++ % WARD] = r;
    bytes += r->room;
    while (in - out == WARD || (bytes > 64ull << 20 && in - out > 1)) {
        Recording *old = ward[out++ % WARD];
        bytes -= old->room;
        COUNT(checks);
        if (old->hash && hash_of(old) != old->hash && COUNT(mismatches) < 8)
            rt_log("nvn: recording check: %p was written to after it was freed", (void *)(old + 1));
        block_give(old, old->room);
    }
    plat_mutex_unlock(&lock);
}

// ---- recordings
static void recording_free(Recording *r) {
    drop_marked(recording_records(r), r->marks, r->nmarks);
    const uint8_t *marks = (const uint8_t *)r->marks, *block = (const uint8_t *)r;
    int apart = r->nmarks && (marks < block || marks >= block + r->room);   // they did not fit into the block
    r->state = RECORDING_GONE;
    COUNT(freed);
    if (nvn_rec_checking && !apart) to_ward(r);
    else {
        if (apart) free(r->marks);
        block_give(r, r->room);
    }
}
static void recording_drop(Recording *r) {
    if (!__atomic_sub_fetch(&r->refs, 1, __ATOMIC_ACQ_REL)) recording_free(r);
}

// Makes the block at r, with its records in place, a recording with one reference.
static Recording *recording_make(Recording *r, size_t room, uint64_t bytes, uint64_t hw, Traits has, const uint32_t *marks,
                                 uint32_t nmarks) {
    size_t size = sizeof *marks * nmarks, at = sizeof *r + bytes;
    *r = (Recording){.bytes = bytes, .room = room, .hw = hw, .nmarks = nmarks, .refs = 1, .has = has, .state = RECORDING_LIVE};
    r->marks = room - at >= size ? (uint32_t *)(void *)((uint8_t *)r + at) : malloc(size);
    if (!r->marks) rt_fatal("nvn: no memory for a recording's marks");
    if (nmarks) memcpy(r->marks, marks, size);
    if (nvn_rec_checking) r->hash = hash_of(r);
    return r;
}
static Recording *recording_copy(const uint8_t *records, uint64_t bytes, uint64_t hw, Traits has, const uint32_t *marks,
                                 uint32_t nmarks) {
    size_t room;
    Recording *r = block_take(sizeof *r + bytes + sizeof *marks * nmarks, &room);
    memcpy(r + 1, records, bytes);
    return recording_make(r, room, bytes, hw, has, marks, nmarks);
}

// Live recordings are in two tables, by handle and by the 64 KiB page of control memory they stand for. Both are arrays
// of chains with a lock for every 64th chain, so recording threads looking up handles rarely meet the one that adds
// memory. A recording has the reference of its control memory while it is in the tables, and leaves the page table first:
// whoever takes it out there does the rest alone.
enum { CHAINS = 1 << 14, LOCKS = 64, PAGE_BITS = 16 };
typedef struct { Recording *chain[CHAINS]; struct { _Alignas(64) PlatMutex lock; } of[LOCKS]; } Table;
static Table by_handle, by_page;
static inline uint32_t chain_of(uint64_t key) { return (uint32_t)(key * 0x9e3779b97f4a7c15ull >> 50); }
static inline PlatMutex *lock_of(Table *t, uint32_t chain) { return &t->of[chain % LOCKS].lock; }

static void recording_list(Recording *r, uint64_t place) {
    uint32_t h = chain_of((uintptr_t)(r + 1)), p = chain_of(place >> PAGE_BITS);
    plat_mutex_lock(lock_of(&by_handle, h));
    r->next_handle = by_handle.chain[h];
    by_handle.chain[h] = r;
    plat_mutex_unlock(lock_of(&by_handle, h));
    if (!place) return;                          // no control memory: nothing can end it
    r->place = place;
    plat_mutex_lock(lock_of(&by_page, p));
    r->next_place = by_page.chain[p];
    by_page.chain[p] = r;
    plat_mutex_unlock(lock_of(&by_page, p));
}

// The live recording of a handle, NULL without one; hold: with a reference for the caller.
static Recording *recording_find(uint64_t handle, int hold) {
    uint32_t h = chain_of(handle);
    PlatMutex *lock = lock_of(&by_handle, h);
    plat_mutex_lock_shared(lock);
    Recording *r = by_handle.chain[h];
    while (r && r != recording_of(handle)) r = r->next_handle;
    if (r && hold) __atomic_fetch_add(&r->refs, 1, __ATOMIC_RELAXED);
    plat_mutex_unlock_shared(lock);
    return r;
}
static Recording *recording_need(uint64_t handle, int hold, const char *what) {
    Recording *r = recording_find(handle, hold);
    if (!r)
        rt_fatal("nvn: %s: command handle %#llx is not a live recording (released or never recorded)", what,
                 (unsigned long long)handle);
    return r;
}
int nvn_handle_live(uint64_t handle) { return recording_find(handle, 0) != NULL; }
uint64_t nvn_handle_bytes(uint64_t handle) {
    Recording *r = recording_find(handle, 1);
    uint64_t bytes = r ? r->bytes : 0;
    if (r) recording_drop(r);
    return bytes;
}

// The control memory [from, to) is used anew: the handles recorded with it end.
static void retire(uint64_t from, uint64_t to) {
    if (!from || from >= to) return;
    Recording *ended = NULL;
    uint64_t first = from >> PAGE_BITS, last = (to - 1) >> PAGE_BITS;
    if (last - first >= CHAINS) last = first + CHAINS - 1;   // more pages than chains, which need no second look
    int all = last - first == CHAINS - 1;
    for (uint64_t page = first; page <= last; page++) {
        uint32_t p = all ? (uint32_t)(page - first) : chain_of(page);
        plat_mutex_lock(lock_of(&by_page, p));
        for (Recording **at = &by_page.chain[p], *r; (r = *at);) {
            if (r->place < from || r->place >= to) {
                at = &r->next_place;
                continue;
            }
            *at = r->next_place;
            r->next_place = ended;
            ended = r;
        }
        plat_mutex_unlock(lock_of(&by_page, p));
    }
    while (ended) {
        Recording *r = ended;
        ended = r->next_place;
        uint32_t h = chain_of((uintptr_t)(r + 1));
        plat_mutex_lock(lock_of(&by_handle, h));
        Recording **at = &by_handle.chain[h];
        while (*at != r) at = &(*at)->next_handle;
        *at = r->next_handle;
        plat_mutex_unlock(lock_of(&by_handle, h));
        recording_drop(r);
    }
}

// ---- recorders
static PlatMutex free_lock = PLAT_MUTEX_INIT;
static NvnRecorder *free_recorders;

NvnRecorder *recorder_room(cmd_t *cb, size_t need) {
    NvnRecorder *r = cb->rec;
    if (!r) {
        plat_mutex_lock(&free_lock);
        if ((r = free_recorders)) free_recorders = r->next_free;
        plat_mutex_unlock(&free_lock);
        if (!r && !(r = calloc(1, sizeof *r))) rt_fatal("nvn: no memory for a command recorder");
        r->owner = cb;
        cb->rec = r;
    }
    if (!r->block) {
        r->block = block_first(&r->room);
        r->cur = block_records(r->block);
        r->end = r->block + r->room;
    }
    size_t used = (size_t)(r->cur - r->block);
    if (need > r->room - used) {
        r->block = block_grow(r->block, used + need, &r->room);
        r->cur = r->block + used;
        r->end = r->block + r->room;
    }
    return r;
}
void recorder_more_marks(NvnRecorder *r) {
    uint32_t room = r->room_marks ? 2 * r->room_marks : 256;
    uint32_t *marks = rt_realloc_wait(r->marks, sizeof *marks * room, "nvn: a recording's marks");
    if (!marks) rt_fatal("nvn: no memory for a recording's marks");
    r->marks = marks;
    r->room_marks = room;
}
// Forgets what is recorded so far and keeps the memory for the next recording.
static void recorder_rewind(NvnRecorder *r) {
    if (r->nmarks) drop_marked(block_records(r->block), r->marks, r->nmarks);
    r->nmarks = 0;
    r->has = (Traits){0};
    if (r->block) r->cur = block_records(r->block);
}
// Is the recorder a command buffer points to its own? The game may have moved the object in memory or copied its bytes;
// then the recorder belongs to the original, which may have finalized it since.
static int is_owner(const cmd_t *cb, const char *what) {
    static uint32_t told;
    if (cb->rec->owner == cb) return 1;
    if (__atomic_fetch_add(&told, 1, __ATOMIC_RELAXED) < 8)
        rt_log("nvn: %s on command buffer %p, a copy of the object at %p", what, (const void *)cb, (const void *)cb->rec->owner);
    return 0;
}
static void recorder_free(cmd_t *cb) {
    NvnRecorder *r = cb->rec;
    cb->rec = NULL;
    recorder_rewind(r);
    if (r->block) block_give(r->block, r->room);
    r->block = r->cur = r->end = NULL;
    r->room = 0;
    r->hw = 0;
    r->owner = NULL;
    plat_mutex_lock(&free_lock);
    r->next_free = free_recorders;
    free_recorders = r;
    plat_mutex_unlock(&free_lock);
}

// ---- the command buffer object
#define CB ARG_OBJ(cmd_t)

NVN_PROC(nvnCommandBufferInitialize) {
    cmd_t *cb = CB;
    if (cb->magic == CMD_MAGIC && cb->rec && is_owner(cb, "Initialize")) recorder_free(cb);   // never finalized
    *cb = (cmd_t){.magic = CMD_MAGIC, .dev = arg_p(c, 1), .inline_cur = ~0ull};
    ret_x(c, 1);
}
NVN_PROC(nvnCommandBufferFinalize) {   // its handles stay good
    cmd_t *cb = CB;
    if (cb->rec && is_owner(cb, "Finalize")) recorder_free(cb);
    cb->rec = NULL;
    cb->magic = cb->recording = cb->callback_off = 0;
}
NVN_PROC(nvnCommandBufferIsRecording) { ret_x(c, CB->recording != 0); }

// The game's callback runs when a recording is out of memory. As none is ever used up here, that is when it starts
// without any command memory or ends without any control memory. The callback adds some.
NVN_SET64(nvnCommandBufferSetMemoryCallback, cmd_t, callback)
NVN_SET64(nvnCommandBufferSetMemoryCallbackData, cmd_t, callback_data)
NVN_GET64(nvnCommandBufferGetMemoryCallback, cmd_t, callback)
NVN_GET64(nvnCommandBufferGetMemoryCallbackData, cmd_t, callback_data)
static void callback_switch(Cpu *c, int event) {
    CB->callback_off = (CB->callback_off & ~(1u << event)) | (uint32_t)!ARG_BOOL(1) << event;
}
NVN_PROC(nvnCommandBufferSetCommandMemoryCallbackEnabled) { callback_switch(c, NVN_COMMAND_BUFFER_MEMORY_EVENT_OUT_OF_COMMAND_MEMORY); }
NVN_PROC(nvnCommandBufferSetControlMemoryCallbackEnabled) { callback_switch(c, NVN_COMMAND_BUFFER_MEMORY_EVENT_OUT_OF_CONTROL_MEMORY); }
static void out_of_memory(Cpu *c, cmd_t *cb, int event) {
    static const uint64_t least[] = {512, 256};   // what DeviceGetInteger names as the smallest useful amounts
    if (!cb->callback || cb->callback_off >> event & 1) return;
    NVN_LOG("command buffer %p: memory callback %#llx, event %d", (void *)cb, (unsigned long long)cb->callback, event);
    rt_call(c, cb->callback, 4, (uint64_t)(uintptr_t)cb, (uint64_t)event, least[event], cb->callback_data);
}

// void nvnCommandBufferAddCommandMemory(NVNcommandBuffer *cb, const NVNmemoryPool *pool, ptrdiff_t offset, size_t size):
// counting starts again. Several command buffers may be given the same memory, which nobody writes to.
static uint64_t hw_of(const cmd_t *cb) { return cb->rec ? cb->rec->hw : 0; }
NVN_PROC(nvnCommandBufferAddCommandMemory) {
    cmd_t *cb = CB;
    cb->mem_size = arg_x(c, 3);
    cb->hw_added = hw_of(cb);
}
// void nvnCommandBufferAddControlMemory(NVNcommandBuffer *cb, void *memory, size_t size)
NVN_PROC(nvnCommandBufferAddControlMemory) {
    cmd_t *cb = CB;
    uint64_t size = arg_x(c, 2);
    retire(arg_x(c, 1), arg_x(c, 1) + size);
    cb->ctl = arg_p(c, 1);
    cb->ctl_size = size;
    cb->ctl_used = 0;
}
// Never more used than given: the game would take the difference for a very large number.
static uint64_t command_used(const cmd_t *cb) {
    uint64_t used = hw_of(cb) - cb->hw_added;
    return used < cb->mem_size ? used : cb->mem_size;
}
static uint64_t control_used(const cmd_t *cb) { return cb->ctl_used < cb->ctl_size ? cb->ctl_used : cb->ctl_size; }
NVN_GET64(nvnCommandBufferGetCommandMemorySize, cmd_t, mem_size)
NVN_PROC(nvnCommandBufferGetCommandMemoryUsed) { ret_x(c, command_used(CB)); }
NVN_PROC(nvnCommandBufferGetCommandMemoryFree) { ret_x(c, CB->mem_size - command_used(CB)); }
NVN_GET64(nvnCommandBufferGetControlMemorySize, cmd_t, ctl_size)
NVN_PROC(nvnCommandBufferGetControlMemoryUsed) { ret_x(c, control_used(CB)); }
NVN_PROC(nvnCommandBufferGetControlMemoryFree) { ret_x(c, CB->ctl_size - control_used(CB)); }

// ---- Begin and End
NVN_PROC(nvnCommandBufferBeginRecording) {
    cmd_t *cb = CB;
    need_ways();
    if (cb->recording) rt_log("nvn: BeginRecording on command buffer %p while it records", (void *)cb);
    if (cb->rec && !is_owner(cb, "BeginRecording")) {
        cb->hw_added -= hw_of(cb);               // a new recorder counts from 0
        cb->rec = NULL;
    }
    NvnRecorder *r = recorder_for(cb, EDGE);
    recorder_rewind(r);
    cb->recording = 1;
    *(op_hdr *)(void *)r->cur = (op_hdr){OP_BEGIN, EDGE};
    r->cur += EDGE;
    r->hw_begin = r->hw;
    if (!cb->mem_size) out_of_memory(c, cb, NVN_COMMAND_BUFFER_MEMORY_EVENT_OUT_OF_COMMAND_MEMORY);
}

// The block itself becomes the recording, when the records fill enough of it, and the recorder gets another one of the
// size its recordings need. NULL: it is to be copied.
static Recording *give_block(NvnRecorder *r, uint64_t bytes) {
    size_t used = (size_t)(r->cur - r->block), room = r->room, next_room;
    if (!RT_KNOB_ON(hand_over) || bytes < HAND_MIN || used < room / 2 || room > HAND_MAX) return NULL;
    uint8_t *next = block_try(room, &next_room);
    if (!next) return NULL;                      // the copy is smaller, and may wait for memory
    Recording *made = recording_make((Recording *)(void *)r->block, room, bytes, r->hw - r->hw_begin, r->has, r->marks, r->nmarks);
    r->block = next;
    r->room = next_room;
    r->end = next + next_room;
    return made;
}
// NVNcommandHandle nvnCommandBufferEndRecording(NVNcommandBuffer *cb)
NVN_PROC(nvnCommandBufferEndRecording) {
    cmd_t *cb = CB;
    if (!cb->recording || !cb->rec) rt_fatal("nvn: EndRecording on command buffer %p, which does not record", (void *)cb);
    if (!cb->ctl_size) out_of_memory(c, cb, NVN_COMMAND_BUFFER_MEMORY_EVENT_OUT_OF_CONTROL_MEMORY);
    NvnRecorder *r = recorder_for(cb, EDGE);
    *(op_hdr *)(void *)r->cur = (op_hdr){OP_END, EDGE};
    r->cur += EDGE;
    const uint8_t *records = block_records(r->block);
    uint64_t bytes = (uint64_t)(r->cur - records);
    int own = is_owner(cb, "EndRecording");
    if (bytes < 2 * EDGE) rt_fatal("nvn: EndRecording on command buffer %p, whose original was finalized", (void *)cb);
    Recording *made = own ? give_block(r, bytes) : NULL;
    if (made) COUNT(handed);
    else {
        made = recording_copy(records, bytes, r->hw - r->hw_begin, r->has, r->marks, r->nmarks);
        COUNT(copied);
    }
    // The references the marks stood for are the recording's now, unless the records also stay another object's.
    if (own) {
        r->nmarks = 0;
        r->cur = block_records(r->block);
    } else {
        share_marked(records, r->marks, r->nmarks);
        r->cur -= EDGE;
    }
    cb->recording = 0;
    recording_list(made, cb->ctl ? (uintptr_t)cb->ctl + (cb->ctl_used < cb->ctl_size ? cb->ctl_used : 0) : 0);
    cb->ctl_used += CONTROL_PER_RECORDING;
    ret_x(c, (uintptr_t)(made + 1));
}

// ---- one recording in another
// CopyCommands and CallCommands both end in the same picture. A copy takes the callee's records over. A call names the
// callee, if its records can stay as they are: a submit writes into deferred binds, and fence syncs are looked for in the
// submitted recording alone (nvn_submit_fence_syncs). Small ones are copied too, they are cheaper to replay in line.
//
// The callee may end at any time after this, so the caller holds a reference to all it takes over.
static void take_over(cmd_t *cb, uint64_t handle, int call) {
    const char *what = call ? "CallCommands" : "CopyCommands";
    if (!handle) rt_fatal("nvn: %s with a null handle", what);
    Recording *from = recording_need(handle, 1, what);
    if (nvn_rec_checking) check(from, what);
    uint64_t body = from->bytes - 2 * EDGE;
    if (call && RT_KNOB_ON(by_ref) && body >= CALL_MIN && !from->has.deferred && !from->has.fences && from->has.depth < CALL_LIMIT) {
        p_jump *p = RECORD(cb, OP_CALL, p_jump);
        NvnRecorder *r = cb->rec;
        p->target = handle;
        recorder_mark(r, record_start(p), MARK_CALL);   // takes the reference over
        r->hw -= EDGE + sizeof *p;               // the console notes a call in control memory only
        if (r->has.depth <= from->has.depth) r->has.depth = from->has.depth + 1;
        if (tell) COUNT(called);
        return;
    }
    if (body) {
        NvnRecorder *r = recorder_for(cb, body);
        const uint8_t *records = recording_records(from) + EDGE;
        uint32_t shift = (uint32_t)(r->cur - block_records(r->block)) - EDGE;
        memcpy(r->cur, records, body);
        r->cur += body;
        while (r->room_marks - r->nmarks < from->nmarks) recorder_more_marks(r);
        for (uint32_t i = 0; i < from->nmarks; i++) r->marks[r->nmarks + i] = from->marks[i] + shift;
        r->nmarks += from->nmarks;
        share_marked(recording_records(from), from->marks, from->nmarks);
        r->has.deferred += from->has.deferred;
        r->has.fences += from->has.fences;
        if (r->has.depth < from->has.depth) r->has.depth = from->has.depth;
        if (!call) r->hw += from->hw;
    }
    if (tell) COUNT(inlined);
    recording_drop(from);
}
// void nvnCommandBuffer{Copy,Call}Commands(NVNcommandBuffer *cb, int count, const NVNcommandHandle *handles). A call
// costs 24 bytes of control memory on the console, and the game takes a command buffer that used neither kind of memory
// for an empty one.
NVN_PROC(nvnCommandBufferCopyCommands) {
    const uint64_t *handles = arg_p(c, 2);
    for (int i = 0, n = ARG_I(1); i < n; i++) take_over(CB, handles[i], 0);
}
NVN_PROC(nvnCommandBufferCallCommands) {
    cmd_t *cb = CB;
    const uint64_t *handles = arg_p(c, 2);
    int n = ARG_I(1);
    need_ways();
    for (int i = 0; i < n; i++, cb->ctl_used += CONTROL_PER_CALL) take_over(cb, handles[i], 1);
}

// ---- the submit
// Uniform buffer binds in replay order for the uniform snapshot (vk_usnap.c), which would have to find them in the
// records again otherwise. One list per submitting thread, of its last submission.
static int binds_wanted;
typedef struct { p_bind_buf *v; uint32_t n, room; uint64_t *handles; int nhandles, room_handles, valid; } Binds;
static _Thread_local Binds binds;
void nvn_submit_ubo_log(int on) { __atomic_store_n(&binds_wanted, on, __ATOMIC_RELAXED); }

static void binds_begin(Binds *b, const uint64_t *handles, int n) {
    if (n > b->room_handles) {
        free(b->handles);
        b->handles = malloc(sizeof *handles * (size_t)n);
        b->room_handles = b->handles ? n : 0;
    }
    b->valid = n > 0 && n <= b->room_handles;
    b->n = 0;
    b->nhandles = n;
    if (b->valid) memcpy(b->handles, handles, sizeof *handles * (size_t)n);
}
static void binds_add(Binds *b, const p_bind_buf *bind) {
    if (b->n == b->room) {
        uint32_t room = b->room ? 2 * b->room : 4096;
        p_bind_buf *v = realloc(b->v, sizeof *v * room);
        if (!v) {
            b->valid = 0;                        // the snapshot walks the records itself then
            return;
        }
        b->v = v;
        b->room = room;
    }
    b->v[b->n++] = *bind;
}
int nvn_submit_ubo_binds(const uint64_t *handles, int n, const p_bind_buf **out, uint32_t *count) {
    Binds *b = &binds;
    if (!b->valid || n != b->nhandles || memcmp(handles, b->handles, sizeof *handles * (size_t)n)) return 0;
    b->valid = 0;
    *out = b->v;
    *count = b->n;
    return 1;
}

// A deferred bind names an array of the game's, and the console reads it at the submit: the game fills its material
// tables after recording, and with the next frame's handles right after submitting.
static void read_handles(p_bind_handles *b) {
    const uint64_t *now = (const uint64_t *)(uintptr_t)b->src;
    size_t size = sizeof *now * (size_t)b->n;
    if (memcmp(b->h, now, size)) memcpy(b->h, now, size);   // most are the same again: leave the memory clean
}
// What a submission has to do in r and the recordings it calls. b: collect the uniform binds too, or NULL.
static void prepare(Recording *r, Binds *b) {
    if (nvn_rec_checking) check(r, "submit");
    else if (!r->has.deferred && !b) return;     // a called recording never has deferred binds
    enum { AHEAD = 64 };                         // these binds lie too far apart for the processor to guess the next one
    for (uint32_t i = 0; i < r->nmarks; i++) {
        uint32_t kind = r->marks[i] & MARK_KIND;
        if (i + AHEAD < r->nmarks && (r->marks[i + AHEAD] & MARK_KIND) == MARK_DEFERRED)
            __builtin_prefetch(marked(r, r->marks[i + AHEAD]), 1);
        if (kind > MARK_CALL) continue;
        void *at = marked(r, r->marks[i]), *payload = (op_hdr *)at + 1;
        if (kind == MARK_DEFERRED) read_handles(payload);
        else if (kind == MARK_CALL) prepare(callee_at(at), b);
        else if (b && b->valid) binds_add(b, payload);
    }
}
static void tell_counts(uint64_t now) {
    if (!tell || now % TELL_EVERY) return;
    uint64_t planned[3];
    gfx_replay_job_stats(planned);
    rt_log("nvn: recordings at submit %llu: %llu handed over, %llu copied, %llu freed; %llu calls by reference, %llu in "
           "line; %llu copies for deferred binds; %llu checks, %llu mismatches; planned replay records at a wrong op %llu, "
           "behind a repeated record %llu, unrun %llu", (unsigned long long)now, (unsigned long long)counts.handed,
           (unsigned long long)counts.copied, (unsigned long long)counts.freed, (unsigned long long)counts.called,
           (unsigned long long)counts.inlined, (unsigned long long)counts.clones, (unsigned long long)counts.checks,
           (unsigned long long)counts.mismatches, (unsigned long long)planned[0], (unsigned long long)planned[1],
           (unsigned long long)planned[2]);
}

static uint64_t prepare_ns, prepare_calls;
void nvn_submit_prepare_ns(uint64_t *ns, uint64_t *calls) { *ns = prepare_ns, *calls = prepare_calls; }

void nvn_submit_prepare(const uint64_t *handles, int n) {
    uint64_t since = rt_trace & RT_TRACE_PERF ? kern_now_ns() : 0;
    uint64_t now = __atomic_add_fetch(&submits, 1, __ATOMIC_RELAXED);
    Binds *b = __atomic_load_n(&binds_wanted, __ATOMIC_RELAXED) ? &binds : NULL;
    binds.valid = 0;
    if (b) binds_begin(b, handles, n);
    for (int i = 0; i < n; i++) prepare(recording_need(handles[i], 0, "QueueSubmitCommands"), b);
    tell_counts(now);
    if (!since) return;
    __atomic_fetch_add(&prepare_ns, kern_now_ns() - since, __ATOMIC_RELAXED);
    __atomic_fetch_add(&prepare_calls, 1, __ATOMIC_RELAXED);
}

// With a replay thread, submissions wait their turn. Each holds a reference to its recordings, noted here in the order
// of the submissions. The caller's lock around prepare and submit guards the queue too.
typedef struct { uint64_t submit; Recording *r; } Hold;
static Hold *holds;
static uint32_t hold_first, hold_count, hold_room;   // a ring; the room is a power of two
static void hold(Recording *r, uint64_t submit) {
    if (hold_count == hold_room) {
        uint32_t room = hold_room ? 2 * hold_room : 256;
        Hold *more = malloc(sizeof *more * room);
        if (!more) rt_fatal("nvn: no memory for the list of waiting recordings");
        for (uint32_t i = 0; i < hold_count; i++) more[i] = holds[(hold_first + i) & (hold_room - 1)];
        free(holds);
        holds = more;
        hold_first = 0;
        hold_room = room;
    }
    holds[(hold_first + hold_count++) & (hold_room - 1)] = (Hold){submit, r};
}
static void let_go(uint64_t done) {
    for (; hold_count && holds[hold_first].submit <= done; hold_count--) {
        recording_drop(holds[hold_first].r);
        hold_first = (hold_first + 1) & (hold_room - 1);
    }
}

void nvn_submit_prepare_async(const uint64_t *handles, uint64_t *out, int n) {
    uint64_t now = __atomic_add_fetch(&submits, 1, __ATOMIC_RELAXED), done = replayed();
    let_go(done);
    for (int i = 0; i < n; i++) {
        Recording *r = recording_need(handles[i], 1, "QueueSubmitCommands");
        if (r->has.deferred && r->last_submit > done && r->last_submit != now) {
            // An earlier submission still waits with the handles in r. This one gets a recording of its own.
            Recording *own = recording_copy(recording_records(r), r->bytes, r->hw, r->has, r->marks, r->nmarks);
            share_marked(recording_records(own), own->marks, own->nmarks);
            recording_drop(r);
            r = own;
            COUNT(clones);
        }
        r->last_submit = now;
        hold(r, now);
        prepare(r, NULL);
        out[i] = (uintptr_t)(r + 1);
    }
    tell_counts(now);
}

// The console signals such a sync when the GPU gets to the command. Here it goes with the whole submission, which is
// never earlier. The game does not record any; mod plugins do. These are the game's handles, not the copies made above:
// those may be gone by now.
void nvn_submit_fence_syncs(const uint64_t *handles, int n, uint64_t fence) {
    for (int i = 0; i < n; i++) {
        Recording *r = recording_of(handles[i]);
        for (uint32_t k = 0; r->has.fences && k < r->nmarks; k++)
            if ((r->marks[k] & MARK_KIND) == MARK_FENCE)
                nvn_sync_fence(((const p_fence_sync *)((const op_hdr *)marked(r, r->marks[k]) + 1))->sync, fence);
    }
}
