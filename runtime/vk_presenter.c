// The present thread: see vk_presenter.h.
#include "vk_presenter.h"

#include "flight.h"
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_shown.h"

// Pictures are counted: given to this thread, taken by it, and on the GPU's queue. A drain waits for the count given
// when it was called. Waiting for "nothing under way" instead may never end while another thread keeps presenting: the
// callers are game threads, and a movie's was once held for 13 s that way.
static PlatMutex lock = PLAT_MUTEX_INIT;
static PlatCond moved = PLAT_COND_INIT;
static uint64_t given, taken, queued;
static Picture next;
static int32_t pairs;   // the last picture came with a generated one

int gfx_frame_gen_live(void) { return __atomic_load_n(&pairs, __ATOMIC_RELAXED); }

static void count(uint64_t *n) {
    plat_mutex_lock(&lock);
    ++*n;
    plat_cond_broadcast(&moved);
    plat_mutex_unlock(&lock);
}

static void drawn(uint64_t value) {   // waits for the GPU, a second at most: a lost device must not hold the window
    VkSemaphoreWaitInfo wait = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1,
                                .pSemaphores = &vk_ctx()->timeline, .pValues = &value};
    vkWaitSemaphores(vk_ctx()->device, &wait, 1000000000);
}

// A timer alone comes back up to half a millisecond late: it sleeps to one before and gives way to others until then.
static void wait_until(uint64_t at) {
    uint64_t now;
    while ((now = kern_now_ns()) < at)
        if (at - now > 1500000) plat_wait_ns(at - now - 1000000);
        else plat_yield();
}

// Shows a generated picture and the game's. The display shows a picture when the GPU has drawn it, and both come off the
// GPU together: only a wait for the GPU before each puts the time between them on the screen.
static void show_pair(PairPace *pace, uint64_t slot, uint64_t frame_done, uint64_t all_done) {
    uint64_t t0 = kern_now_ns();
    drawn(frame_done);
    uint64_t waited = kern_now_ns() - t0;
    wait_until(slot);
    uint64_t now = kern_now_ns(), second = pair_second_at(pace, now);
    shown_picture(SHOWN_GENERATED, now);
    vk_present_flip();
    drawn(all_done);
    wait_until(second);
    now = kern_now_ns();
    shown_picture(SHOWN_SECOND, now);
    vk_present_flip();
    shown_pair_waited((double)waited / 1e6, second && now > second ? (double)(now - second) / 1e6 : 0);
}

static void show(const Picture *p, PairPace *pace, int wait_ready) {
    const int *crop = p->cropped ? p->crop : NULL;
    if (flight_on) vk_thumbs_frame(p->frame);
    vk_reflex_present_frame(p->id), vk_reflex_submit_frame(p->id);   // the blit and the value after it are the frame's
    // The newest submission is the frame's last, its generated picture included: others wait until `queued` counts it.
    uint64_t frame_done = p->generated ? vk_sync_issued() : 0;
    int pair = p->generated && vk_present_blit_pair(p->generated, p->generated_format, p->image, p->format, p->w, p->h, crop);
    if (!p->generated) vk_present_blit(p->image, VK_IMAGE_LAYOUT_GENERAL, p->format, p->w, p->h, crop);
    uint64_t done = vk_sync_submit(NULL, 0);   // a value of the blit's own: what it reads is freed after it
    if (p->value && done != p->value)
        rt_fatal("vk: the present of frame %llu signalled %llu, queued as %llu", (unsigned long long)p->frame,
                 (unsigned long long)done, (unsigned long long)p->value);
    uint64_t number = 0;
    if (way_wanted()) {
        number = way_open(&(FrameWay){.frame = p->frame, .slot = p->slot, .called = p->called, .step = p->step});
        vk_completion_add(done, way_drawn, (void *)(uintptr_t)number);
    }
    count(&queued);
    uint64_t t0 = kern_now_ns(), ready = t0;
    if (pair) {
        show_pair(pace, p->slot, frame_done, done);
    } else {
        pace->last = 0;   // the next pair is no neighbour of the one before
        // With FIFO and mailbox the window system waits for the blit. A late frame keeps its slot, so the next is on time.
        if (wait_ready && vk_present_is_immediate()) drawn(done), ready = kern_now_ns();
        wait_until(p->slot);
        shown_picture(SHOWN_ALONE, kern_now_ns());
        vk_present_flip();
    }
    if (number) way_handed(number, t0, ready, kern_now_ns());
}

static void present_thread(void *arg) {
    (void)arg;
    perf_core_thread(PCORE_PRESENT);
    int wait_ready = rt_knob("PRESENT_READY", "0");
    PairPace pace = {0};
    for (;;) {
        plat_mutex_lock(&lock);
        while (taken == given) plat_cond_wait(&moved, &lock);
        Picture p = next;
        taken++;
        plat_cond_broadcast(&moved);
        plat_mutex_unlock(&lock);
        show(&p, &pace, RT_KNOB_ON(wait_ready));
        vk_pipeline_autosave();
    }
}

void vkp_show(const Picture *p) {
    static int started;
    __atomic_store_n(&pairs, p->generated != VK_NULL_HANDLE, __ATOMIC_RELAXED);
    plat_mutex_lock(&lock);
    if (!started && !plat_thread_spawn(present_thread, NULL, "vk present", 0)) rt_fatal("vk: cannot start the present thread");
    started = 1;
    while (taken < given) plat_cond_wait(&moved, &lock);
    next = *p;
    given++;
    plat_cond_broadcast(&moved);
    plat_mutex_unlock(&lock);
}

void vk_present_drain(void) {
    uint64_t t0 = perf_begin();
    plat_mutex_lock(&lock);
    for (uint64_t until = given; queued < until;) plat_cond_wait(&moved, &lock);
    plat_mutex_unlock(&lock);
    perf_end(PERF_DRAIN, t0);
}
