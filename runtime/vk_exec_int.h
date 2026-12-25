// What vk_exec.c (a submission in one stream) and vk_chunks.c (a submission on several threads) share.
#pragma once
#include "host.h"
#include "nvn_api.h"
#include "vk.h"
#include "vk_exec.h"

// ---- the ops of a submission, in the order the GPU meets them

// The replay, the scan and the counting read a submission through the same cursor, so an op has the same number in all of
// them. What only leads on (a jump, a call, the begin and end of a recording) is followed here and never handed out.
// A copy of a cursor goes on from the same op.
#define CALLS 8
typedef struct {
    const op_hdr *h;                     // the next record
    const uint64_t *handles;             // the submission's recordings after the current one
    int left, depth;
    const op_hdr *back[CALLS];           // where the open calls go on
} OpCursor;

static inline const op_hdr *ops_enter(uint64_t handle) {
    if (__builtin_expect(nvn_rec_checking, 0)) nvn_rec_check(handle);
    return nvn_op_first(handle);
}

static inline OpCursor ops_of(const uint64_t *handles, int n) {
    return (OpCursor){.h = n > 0 ? ops_enter(handles[0]) : NULL, .handles = handles + 1, .left = n - 1};
}

static inline const op_hdr *ops_next(OpCursor *c) {   // NULL: that was all
    for (const op_hdr *h = c->h; h;) {
        if (__builtin_expect(h->op >= OP_COUNT_ || h->size < sizeof *h || h->size & 7, 0))
            rt_fatal("vk: corrupt command record at %p: op %u size %u", (const void *)h, h->op, h->size);
        const p_jump *to = nvn_op_payload(h);
        switch (h->op) {
        case OP_BEGIN: h = nvn_op_next(h); break;
        case OP_JUMP: h = nvn_op_first(to->target); break;
        case OP_CALL:
            if (c->depth == CALLS) rt_fatal("vk: more than %d command buffers call each other", CALLS);
            c->back[c->depth++] = nvn_op_next(h);
            h = ops_enter(to->target);
            break;
        case OP_END:
            if (c->depth) h = c->back[--c->depth];
            else if (c->left > 0) c->left--, h = ops_enter(*c->handles++);
            else h = NULL;
            break;
        default: c->h = nvn_op_next(h); return h;
        }
    }
    c->h = NULL;
    return NULL;
}

// What an op does, as far as more than one of the three readers asks.
enum {
    OPK_DRAW = 1, OPK_DISPATCH = 2, OPK_BIND = 4, OPK_UPDATE = 8,   // vk_exec_op_draw
    OPK_XFER = 16,                                                  // vk_exec_op_xfer
    OPK_COPY = 32,    // a copy or texture clear: a frame dump shows it
    OPK_ENDS = 64,    // no pass stays open over it
    OPK_FLUSH = 128,  // effects waiting for the scene to be read run before it (vk_fx_flush)
    OPK_WRITES = 256, // may have the GPU write a range of uniforms the submission's snapshot holds (vk_usnap_drop_at)
};
extern const uint16_t op_kinds[OP_COUNT_];

// ---- vk_exec.c

void exec_reset(VkExec *ex);                                       // a new context: the state NVN starts with
void exec_begin(VkExec *ex, VkCommandBuffer cb, uint64_t fence);   // this thread records into cb, which is empty, with ex
void exec_here(VkExec *ex);         // this thread goes on with ex, as it was; NULL: it records nothing
void exec_bound_lost(VkExec *ex);   // cb holds other bindings and dynamic state than ex recorded into it
// The ops from the cursor's on, up to the one numbered `end` (not with it) or the last.
void exec_ops(VkExec *ex, OpCursor *c, uint32_t end);
int exec_state_op(VkExec *ex, uint32_t op, const void *payload);   // a write of fixed-function state: 1, any other op: 0
void exec_counted(VkExec *ex);      // the context's counters go into vk_exec_frame (submitting thread)
extern uint64_t exec_parts;         // command buffers handed over before their submission's last, since the last summary

// ---- vk_chunks.c

// Records the submission in chunks if that is on and worth it. 0: nothing was done. since: when its recording began.
int chunks_record(VkExec *ex, const uint64_t *handles, int n, uint64_t since);
void chunks_run_planned(VkExec *ex, const op_hdr *next);   // the record ex->jobs[ex->job_i], planned for the op next
void chunks_contexts(void (*fn)(VkExec *ex));
void chunks_summary(uint64_t submissions);     // TOTK_TRACE=perf: since the last call, of that many submissions
