// Recordings, from the first command to the last use: what the files of the command side share.
//
// The game gives a command buffer memory for hardware commands. Nothing is written there. Commands become records
// (nvn_rec.h) in a block of host memory that the command buffer's recorder owns. EndRecording turns a block into a
// Recording, whose records never move again, and its handle is the address of the first one.
//
//   block:  | Recording |  records, OP_BEGIN to OP_END  | marks, if they fit |     |
//
// The space for the Recording lies in front of the records from the start, so a well filled block can become the
// recording as it is. A sparse one is copied into a block of the right size.
//
// Some records need work outside the replay: a handle array the submit reads, a texture copy or a called recording that
// must stay alive. A recorder notes where those are while it records, and every later step goes through these marks
// instead of through all records.
#pragma once
#include "nvn_api.h"

// A mark: the record's or the pointer's offset from OP_BEGIN, a multiple of 8, with one of these in the low bits.
enum {
    MARK_UBO,            // an OP_BIND_UBO record
    MARK_DEFERRED,       // a bind record whose handles the submit reads
    MARK_CALL,           // an OP_CALL record: one reference to the recording it names
    MARK_FENCE,          // an OP_FENCE_SYNC record
    MARK_PIN,            // a const tex_t * within a record: one reference to that texture copy
    MARK_KIND = 7
};
typedef struct { uint32_t deferred, fences, depth; } Traits;   // how many of those marks; how deep the calls nest

typedef struct Recording Recording;
struct Recording {
    Recording *next_handle, *next_place;         // nvn_recording.c: the tables a live recording is in
    uint64_t place;                              // control memory it stands for
    uint64_t bytes, room;                        // of the records; of the whole block
    uint64_t hw;                                 // command memory the console would have used
    uint64_t last_submit;                        // replay on another thread: the last submission that used it
    uint64_t hash;                               // check mode: of the records at EndRecording, 0 not taken
    uint32_t *marks;
    uint32_t nmarks, refs;                       // refs: its control memory, each call, each submission in the queue
    Traits has;
    uint32_t state;                              // RECORDING_*
};
enum { RECORDING_LIVE = 0x4352564e, RECORDING_GONE = 0x44414544 };
_Static_assert(sizeof(Recording) % 16 == 0, "the records behind it start on a 16-byte boundary");
static inline Recording *recording_of(uint64_t handle) { return (Recording *)(uintptr_t)handle - 1; }
static inline uint8_t *recording_records(Recording *r) { return (uint8_t *)(r + 1); }
static inline uint8_t *block_records(uint8_t *block) { return block + sizeof(Recording); }

// ---- blocks (nvn_blocks.c)
// Large blocks are kept for the next user. *room is a block's size, which its owner remembers and gives back with it.
void *block_take(size_t need, size_t *room);     // at least need bytes and not much more; waits for memory, never fails
void *block_try(size_t need, size_t *room);      // the same without waiting; NULL without memory
void *block_first(size_t *room);                 // for a recorder without one: the largest kept block of ordinary size
void *block_grow(void *block, size_t need, size_t *room);   // moves a full recorder's block into one with more room
void block_give(void *block, size_t room);

// ---- texture copies (nvn_pins.c)
const tex_t *pin_take(const NVNtexture *t);      // the copy of t as it is now, with one reference; NULL for NULL
void pin_share(const tex_t *pin);                // one more reference to a copy that has one
void pin_drop(const tex_t *pin);

// ---- the recorder
// Where a command buffer records. Recorders live in host memory for good and go to another command buffer when theirs
// is finalized, so a stale pointer to one is never a pointer to nothing; owner tells whether it is still the right one.
struct NvnRecorder {
    uint8_t *cur, *end, *block;                  // the next record; the end of the block
    uint64_t hw;                                 // hardware bytes of everything recorded so far, never reset
    uint32_t *marks;
    uint32_t nmarks, room_marks;
    Traits has;
    uint64_t hw_begin;                           // hw at BeginRecording
    size_t room;                                 // the block's size
    const cmd_t *owner;
    NvnRecorder *next_free;
};
NvnRecorder *recorder_room(cmd_t *cb, size_t need);   // nvn_recording.c: a recorder with that much space left
void recorder_more_marks(NvnRecorder *r);

// Room for `bytes` of records.
static inline NvnRecorder *recorder_for(cmd_t *cb, size_t bytes) {
    NvnRecorder *r = cb->rec;
    if (__builtin_expect(!r || bytes > (size_t)(r->end - r->cur), 0)) r = recorder_room(cb, bytes);
    return r;
}
static inline void recorder_mark(NvnRecorder *r, const void *at, uint32_t kind) {
    if (__builtin_expect(r->nmarks == r->room_marks, 0)) recorder_more_marks(r);
    r->marks[r->nmarks++] = (uint32_t)((const uint8_t *)at - block_records(r->block)) | kind;
}

// A new record with a zeroed payload. hw is what the command takes in the console's encoding; 0: as much as the record.
//
// The game adds up GetCommandMemoryUsed over its recordings to size memory pools of its own, so that must be the
// console's number: too much, and a pool grows past the heap it comes from. The known sizes are given where the
// commands are; for the rest a record is close.
static inline __attribute__((always_inline)) void *record(cmd_t *cb, uint32_t op, size_t payload, size_t hw) {
    size_t size = (sizeof(op_hdr) + payload + 7) & ~(size_t)7;
    NvnRecorder *r = recorder_for(cb, size);
    op_hdr *h = (op_hdr *)(void *)r->cur;
    r->cur += size;
    r->hw += hw ? hw : size;
    *h = (op_hdr){op, (uint32_t)size};
    memset(h + 1, 0, size - sizeof *h);
    return h + 1;
}
#define RECORD(cb, OP, T) ((T *)record(cb, OP, sizeof(T), 0))
#define RECORD_HW(cb, OP, T, hw) ((T *)record(cb, OP, sizeof(T), hw))
#define RECORD_ARRAY(cb, OP, T, array, n, hw) \
    ((T *)record(cb, OP, offsetof(T, array) + sizeof(((T *)0)->array[0]) * (size_t)(n), hw))
static inline const void *record_start(const void *payload) { return (const op_hdr *)payload - 1; }
