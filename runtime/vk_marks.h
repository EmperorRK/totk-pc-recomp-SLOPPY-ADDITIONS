// Marks that the GPU leaves behind as it goes, to know what it was doing when the device was lost (vk_crumbs.c), and how
// long each pass took (vk_pass_times.c). Included through vk.h.
#pragma once
#include "gfx.h"
#include "vk_device.h"

// ---- crumbs: the steps of a submission. Needs VK_AMD_buffer_marker; without it these do nothing
enum { VK_CRUMB_SUBMIT = 1, VK_CRUMB_SUBMIT_END, VK_CRUMB_UPLOAD, VK_CRUMB_UPLOAD_END, VK_CRUMB_ASTC, VK_CRUMB_PRESENT, VK_CRUMB_PRESENT_END };
void vk_crumbs_init(VkCtx *c);          // when memory can be allocated
void vk_crumbs_release(void);
// The GPU notes when it comes to this place in cb, and again when all before it is over. n tells one from the other: a
// timeline value, or the number of a batch. By the thread that records cb: not the replay's, where the recorder has it.
void vk_crumb(VkCommandBuffer cb, int kind, uint64_t n);
void vk_crumbs_report(void);

// ---- marks: each render pass and dispatch of the replay. With AMD's extension always, with NVIDIA's checkpoints for
// TOTK_PASS_CRUMBS=1, and not at all for 0
enum { VK_PASS_MARKS = 4096 };          // that many are remembered
enum { VK_MARK_PASS = 1, VK_MARK_DISPATCH };
typedef struct {
    uint32_t id;                        // 1 and up; 0: nothing was written here yet
    uint8_t kind;                       // VK_MARK_*
    uint8_t ncolor;                     // how many of color
    uint32_t step;                      // the how-manieth pass, or dispatch, of its submission
    uint32_t w, h, d;                   // the area and layers drawn to; the groups of a dispatch, 0 if the GPU knows them
    uint32_t draws;                     // UINT32_MAX until the end of the pass is recorded
    uint64_t fence;                     // the submission's timeline value
    VkFormat color[8], depth;
    const GfxShader *first[2], *last[2];    // of the first draw and the last, vertex and fragment; a dispatch has first[0]
} VkPassMark;
extern int vk_pass_marks_on;            // since vk_crumbs_init
int vk_pass_marks_want_nv(void);        // whether to ask for NVIDIA's extension
// On the replay's thread: marks the start of a pass or dispatch in cb. The caller fills in the rest of the record. NULL:
// there are no marks.
VkPassMark *vk_pass_mark_begin(VkCommandBuffer cb, int kind, uint64_t fence);
void vk_pass_mark_end(VkCommandBuffer cb, const VkPassMark *m);
void vk_pass_mark_cmd(VkCommandBuffer cb, uint32_t id, int end);    // both, where the recorder thread comes to them
const VkPassMark *vk_pass_mark_record(uint32_t id);                 // NULL: too long ago
int vk_pass_marks_read(uint32_t *started, uint32_t *finished);      // the newest of each, from AMD's; 0: there are none
// Three lines about those two marks. source: the extension they are from.
void vk_pass_marks_format(const char *source, uint32_t started, uint32_t finished, char *out, size_t size);
void vk_pass_marks_report(void);

// ---- TOTK_PASS_TIMES=w<from>-<to>: the GPU's time for each kind of pass and dispatch between these seconds of the world's
// clock. There are marks then, whatever TOTK_PASS_CRUMBS says
extern int vk_pass_times_on;            // from the start until it was logged; atomic
void vk_pass_times_init(VkCtx *c);
void vk_pass_times_release(void);
void vk_pass_times_cmd(VkCommandBuffer cb, uint32_t id, int end);   // from vk_pass_mark_cmd: the timestamp
void vk_pass_times_end(const VkPassMark *m);                        // from vk_pass_mark_end: to be read when the GPU is done
