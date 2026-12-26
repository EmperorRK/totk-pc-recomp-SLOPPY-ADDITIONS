// The game's textures and samplers as images of ours, and how their texels get there. Included through vk.h.
#pragma once
#include "nvn_obj.h"
#include "vk_device.h"

// ---- textures (vk_texture.c)
// An image stands for the texels at one address, read in one way, and is always in VK_IMAGE_LAYOUT_GENERAL. If the CPU can
// write them (mirrored) it is filled when first used and again after a write, until the GPU writes the image itself: from
// then on the image is right and the memory is not. A record is good until something may drop textures.
typedef struct VkTexImage {
    VkImage image;
    VkFormat format;                    // what it was made with, which may be a stand-in for the game's
    VkImageType type;
    VkImageViewType view_type;          // of a view of everything
    VkImageAspectFlags aspect;
    VkImageUsageFlags usage;
    uint32_t width, height, depth, levels, layers, samples;
    uint64_t addr;
    // for views
    uint8_t swz[4];                     // the game's swizzle, unless its view has one
    uint8_t chan[4];                    // where a stand-in format keeps each component
    uint8_t alpha_one;                  // alpha reads as 1
    uint8_t block_views;                // compressed, and drawn to as whole blocks through views of another format, only those
    // whose texels
    uint8_t mirrored, gpu_owned;
    uint8_t bound;                      // in the memory of a pool, not its own
    uint8_t gone;                       // dropped. It lives until the submission is recorded, but its handle may come back as
                                        // another image: remember nothing by it
    uint8_t scale;                      // so many times the game's size each way (shadow maps, TOTK_SHADOW_SCALE); in width and height
    uint8_t fb_usage;                   // made for VK_FEEDBACK_LAYOUT
    uint8_t fb_learned;                 // a pass that drew to it has read it: attach it that way
    // what it shows
    uint64_t content_id;                // the same picture has the same number in every run; 0: unknown
    uint8_t matl_mark, matl_map;        // vk_matlayer.h, by that number; the map is off by one, 0: none
    uint8_t item;                       // vk_itemtype.h, as of item_gen; 0 there: not asked since it was filled
    uint32_t item_gen;
} VkTexImage;

void vk_texture_register(int id, const tex_t *t, const view_t *v);  // what the game puts in a slot
void vk_texture_release(const tex_t *t);    // the game is done with it. Slots that still name it keep it
void vk_texture_range_gone(uint64_t lo, uint64_t size, VmaAllocation alloc);    // the memory goes: all images there do
void vk_texture_shutdown(void);

const VkTexImage *vk_texture_get(const tex_t *t);   // made if need be, and up to date. NULL: a buffer, or no such format
const VkTexImage *vk_texture_revive(const tex_t *t, uint32_t op);   // only if it is there; in use again from this op on
const VkTexImage *vk_texture_by_id(int id, view_t *view, int *has_view);    // of a slot, or what took its place in memory
// Many at once: the lock is taken around them, and what ends in _locked needs it.
void vk_texture_lock(void);
void vk_texture_unlock(void);
const VkTexImage *vk_texture_by_id_locked(int id, view_t *view, int *has_view);
uint8_t vk_texture_item_locked(const VkTexImage *img);
int vk_texture_slot_of_locked(VkImage image);       // a slot that names it, or -1. Looks at every one

// Whether a slot would still give the same answer. None of these takes the lock.
uint32_t vk_texture_slots_gen(void);        // no: this moved, so some slot may not
uint64_t vk_texture_slot_token(int id);     // moved: this one may not. Ask before the lookup, not after; 0: never keep it. It
                                            // moves before the one above does
void vk_texture_own_changed(void);          // an image of ours stands in for slots, and it is another now
int vk_texture_slot_checked(int id);        // it was brought up to date for this submission, so asking again only looks it up
int vk_texture_slot_moves(int id);          // it changes hands during this submission: the answer depends on the op

// For who remembers a descriptor, with the lock and right after the lookup: when must the texels be looked at again?
enum {
    VK_TEXCHK_PULL,         // each submission
    VK_TEXCHK_REGIONS,      // after a write into [*addr, *addr + *size) with a number above *gen (vk_mem_snap_clean)
    VK_TEXCHK_NONE          // never
};
int vk_texture_push_base(const VkTexImage *img, uint32_t *gen, uint64_t *addr, uint64_t *size);
uint32_t vk_texture_uploads_here(void);     // images this thread has filled

void vk_texture_new_submit(void);           // a submission begins, and with it an epoch: textures are looked at anew
uint32_t vk_texture_epoch(void);

// Images that the GPU writes
void vk_texture_gpu_written(const tex_t *t);
void vk_texture_storage_written(const VkTexImage *img);             // through a storage image
void vk_texture_storage_bound_locked(const VkTexImage *img);        // may be, by the submission that is recorded
uint64_t vk_texture_last_write(const tex_t *t);     // the newest submission that did, or will; 0: none

// Their texels in the game's memory. Small ones go back by themselves; for others the game's read has to wait.
int vk_texture_cpu_stale(uint64_t addr, uint64_t size);             // what is there is older than an image
uint64_t vk_texture_dirty_fence(uint64_t addr, uint64_t size);      // and the submission that wrote the image; 0: it is not
void vk_texture_write_back(uint64_t addr, uint64_t size);           // waits for it, and puts that right
int vk_texture_small_dirty(void);                                   // there are small ones to go back
void vk_texture_write_back_small(uint64_t fence);                   // those that were drawn up to here do
uint64_t vk_texture_oneshot(uint64_t lo, uint64_t hi);              // the newest above lo, up to hi, that drew one which has not
                                                                    // gone back for 16 frames (TOTK_SYNC_AHEAD); 0: none
void vk_texture_eager_record(VkCommandBuffer cb, uint64_t fence);   // TOTK_WB_EAGER: copies them on the GPU, at the end of the
                                                                    // submission that drew them. cb NULL: it had nothing to do
void vk_texture_eager_log(void);

// The game's own copies of texels, from and to its memory (row and img: bytes from one to the next)
void vk_read_texels(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint8_t *dst, uint64_t row, uint64_t img);
void vk_write_texels(const tex_t *t, const view_t *v, const NVNcopyRegion *r, const uint8_t *src, uint64_t row, uint64_t img);
// A write in two halves, when submissions are replayed later: the memory at once, on the game's thread, and the image on the
// replay's when it gets there. NULL: the image needs nothing. *bytes: what the second half holds on to until then.
typedef struct VkTexWrite VkTexWrite;
VkTexWrite *vk_write_texels_begin(const tex_t *t, const view_t *v, const NVNcopyRegion *r, const uint8_t *src, uint64_t row, uint64_t img, uint64_t *bytes);
void vk_write_texels_queued(VkTexWrite *w);

// For the dump, the log and probes
int vk_texture_read_image(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint8_t *dst, uint64_t row, uint64_t img);   // from the image, always
int vk_texture_slot_swz(int id, uint8_t swz[4]);
void vk_texture_debug(const VkTexImage *img, uint32_t *uploads, int *last_change, int *pages_written);
void vk_texture_stats(uint64_t *images, uint64_t *uploads, uint64_t *reuploads);
typedef struct { uint64_t live, released, own_live, own_released, bytes_live, bytes_released; } VkTexCensus;   // own: with memory of their own; the bytes are theirs
void vk_texture_census(VkTexCensus *s);
void vk_texture_released_log(uint64_t frame);

// ---- samplers (vk_sampler.c)
void vk_sampler_register(int id, const samp_par *s);
VkSampler vk_sampler_by_id(int id);         // NULL: the slot is empty
VkSampler vk_sampler_by_id_locked(int id);
VkSampler vk_sampler_point_by_id_locked(int id);    // the same without filtering: for depth, which the Switch does not filter
VkSampler vk_sampler_for(const samp_par *s);
int vk_sampler_params(int id, samp_par *out);       // 0: the slot is empty
uint32_t vk_sampler_gen(void);              // moves when any slot changes
void vk_sampler_dlss_bias(float bias);      // for a picture that is made larger: finer mip levels

// An empty colour slot, for a GPU that must have something there (vk_caps.null_attach, vk_standin.c)
#define VK_EXEC_NULL_ATTACH_FMT VK_FORMAT_R8_UNORM
void vk_exec_null_attach_release(void);

// ---- ASTC (vk_astc.c, vk_astc_time.c), which few graphics cards can read
enum { VK_ASTC_CPU, VK_ASTC_GPU, VK_ASTC_NATIVE };
int vk_astc_mode(void);                     // TOTK_ASTC and what the GPU can do; asked once per device
int vk_astc_native(VkFormat astc);          // images of this format are what they are
int vk_astc_gpu(void);                      // they are RGBA8, unpacked by a shader,
int vk_astc_bc(void);                       // or BC3, packed again by another (TOTK_ASTC_BC)
typedef struct { VkDeviceSize src; uint32_t w, h, slices, level, layer; VkOffset3D offset; } VkAstcRegion;  // src: where its blocks begin, one row after the other
// Into the open upload batch: src_size bytes of blocks (bw x bh texels each) to img, or for bc to the BC3 image img.
// readback, if any, gets the texels too, one region after the other, but not for bc. The barriers around it are those of
// a copy into img, and the caller's. 0: nothing was recorded.
int vk_astc_record(VkCommandBuffer cb, VkBuffer src, VkDeviceSize src_size, const VkAstcRegion *regions, int n, uint32_t bw, uint32_t bh,
                   int srgb, int bc, VkImage img, VkImageAspectFlags aspect, VkBuffer readback);
void vk_astc_stats(uint64_t *dispatches, uint64_t *texels);
void vk_astc_time_enable(int on);           // TOTK_ASTC_TIME: how long that takes the GPU
int vk_astc_time_get(uint32_t bw, uint32_t bh, uint64_t *texels, uint64_t *calls, double *us);
void vk_astc_time_summary(void);
void vk_astc_release(void);

// ---- the Switch's order of texels, undone by a shader (vk_deswizzle.c, TOTK_DESWIZZLE)
enum { VK_DESWZ_CPU, VK_DESWZ_GPU };
int vk_deswz_mode(void);
typedef struct {            // one level of one layer. A segment is 16 bytes
    VkDeviceSize src, dst;
    uint32_t segs;                              // to read: whole blocks, but no more than there are
    uint32_t pitch16, rows, slices;             // to write: segments in a row, rows in a slice
    uint32_t th, td, gobs_x, blocks_y;          // tex_deswizzle.c nvn_bl_offset
} VkDeswzRegion;
// Reads a storage buffer and writes another, with the caller's barriers around it. 0: nothing was recorded, since it can't
// do these.
int vk_deswz_record(VkCommandBuffer cb, VkBuffer src, VkDeviceSize src_off, VkDeviceSize src_size, VkBuffer dst, VkDeviceSize dst_size, const VkDeswzRegion *regions, int n);
int vk_deswz_fits(VkDeviceSize src_off, VkDeviceSize src_size, const VkDeswzRegion *regions, int n, VkDeviceSize dst_most);     // it could; dst is not looked at
void vk_deswz_release(void);
