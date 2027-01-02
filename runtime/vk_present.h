// The picture's way to the window, and what is done to it there. On threads of our own. Included through vk.h.
#pragma once
#include "gfx.h"
#include "png.h"
#include "vk_device.h"

// ---- presents (gfx_present.c)
// Shows the part crop {x, y, w, h} of the w x h image src, all of it for NULL or an empty crop, as large as fits. Opens the
// window if there is none, and shows nothing while it is minimised or being rebuilt. What writes src must be on gfx_queue
// already; for TRANSFER_SRC_OPTIMAL also visible to transfers, for GENERAL that is seen to here. Any thread.
void vk_present_image(VkImage src, VkImageLayout layout, VkFormat format, int w, int h, const int crop[4]);
// In two steps: the blit goes to the GPU, and the flip shows it. A blit that was not shown yet is shown at the next.
void vk_present_blit(VkImage src, VkImageLayout layout, VkFormat format, int w, int h, const int crop[4]);
void vk_present_flip(void);
// With a picture of frame generation in front: both are blitted, and each flip shows one. gen has src's size and is in
// GENERAL, RGBA8 or, for HDR, RGBA16F. 0: only src was, for one flip.
int vk_present_blit_pair(VkImage gen, VkFormat gen_format, VkImage src, VkFormat format, int w, int h, const int crop[4]);
void vk_present_drain(void);            // until every present asked for so far is on the queue (vk_presenter.c)
int vk_present_is_immediate(void);      // it may tear: the swapchain's mode, not the setting (swapchain.c)
int vk_present_reads(VkImage image, uint64_t *frame);   // 1: the blit of this frame may still read it. Takes no lock
void gfx_fit_rect(int cw, int ch, int dw, int dh, int out[4]);  // where a cw x ch picture goes in a dw x dh window (TOTK_ASPECT)
// For probes: while it is on, each present waits for the GPU and keeps a copy of what the window shows.
void vk_present_capture(int on);
int vk_present_captured(const uint8_t **pixels, int *w, int *h, VkFormat *format);  // the last; good until the next. 0: none

// Held around whatever goes to gfx_queue, or to xfer_queue if it is the same. The thread that has it may take it again.
void vk_queue_lock(void);
void vk_queue_unlock(void);
VkResult vk_queue_submit_now(const VkSubmitInfo2 *si);  // one submission under the queue lock, bypassing the recorder
void vk_queue_fini_hold(int on);        // it is held to give back a pool; for VKW_QL_FINI (vk_sync.h)

void gfx_window_resize(int client_w, int client_h);         // back when the swapchain has the new size
void gfx_window_release_vk(void);       // everything here that belongs to the device
unsigned gfx_window_focus_messages(void);                   // how often the game was told of a change of focus
void gfx_vsync_bind_counter(volatile int32_t *counter);     // counts the ticks of the vertical sync, for probes

// ---- low latency (low_latency.c)
int vk_has_reflex(void);
void vk_reflex_submit_frame(uint64_t frame);                // what this thread submits is of that frame; 0: the game's current one
uint64_t vk_reflex_submit_id(void);
void vk_reflex_present_frame(uint64_t frame);               // on the present thread, before its blit

// ---- FSR 1 (vk_fsr.c)
// Records the way of src's crop into the rectangle out of the swapchain image dst, which is in TRANSFER_DST; src is in
// GENERAL. 0: nothing was, and a blit will do.
int vk_fsr_record(VkCommandBuffer cb, unsigned slot, VkImage src, VkFormat format, int sw, int sh, const int crop[4], VkImage dst, const int out[4]);
void vk_fsr_release(void);

// ---- HDR (vk_hdr.c, vk_hdr_pass.c, vk_hdr_srgb.c)
int vk_hdr_wanted(void);                // TOTK_HDR
void vk_hdr_off(void);                  // whatever it says: for probes that look at 8-bit pixels
int vk_hdr_surface_format(const VkSurfaceFormatKHR *offered, uint32_t n, VkSurfaceFormatKHR *out);  // 1: HDR10 is wanted and there
void vk_hdr_set_active(int on);         // whether the swapchain is
int vk_hdr_active(void);
void vk_hdr_metadata(VkSwapchainKHR swapchain, int is_new);
void vk_hdr_support(float out[4]);      // what shaders/hdr_tonemap.frag needs, for the support buffer
// The game draws its picture into a float target and copies that to the window's 8-bit texture. The float one, in place of
// win: when a present takes it, and, on the replay's thread, after the draws up to now (1: there is one).
struct VkTexImage;
void vk_hdr_present_source(const struct VkTexImage *win, VkImage *image, VkFormat *format);
int vk_hdr_copy_source(VkImage win, VkImage *src, VkFormat *format);
void vk_hdr_image_gone(VkImage image);
// Records src's crop as the display's values (PQ) into an RGBA16F image of that size, in GENERAL like src. NULL: it was not.
VkImage vk_hdr_encode(VkCommandBuffer cb, unsigned slot, VkImage src, VkFormat format, const int crop[4]);
VkImageView vk_hdr_ui_target(VkCommandBuffer cb, uint32_t w, uint32_t h);   // RGBA8, for our menu
void vk_hdr_ui_compose(VkCommandBuffer cb, VkImageView window, VkFormat format, uint32_t w, uint32_t h);    // and it goes on top
// Pixels of 10-bit PQ as sRGB bytes, red in the high bits for a2r; in and out may be the same. The second is asked for
// pictures that must be ready at once.
void vk_hdr_to_srgb8(const uint8_t *in, uint8_t *out, size_t pixels, int a2r);
void vk_hdr_to_srgb8_fast(const uint8_t *in, uint8_t *out, size_t pixels, int a2r);
void vk_hdr_release(void);

// ---- contact shadows (vk_contact.c) and cel shading (vk_cel.c)
int vk_contact_strength(void);          // TOTK_CONTACT_SHADOWS, percent
void vk_contact_release(void);
int vk_cel_enabled(void);               // TOTK_CEL_SHADING
const GfxShader *vk_cel_select(const GfxShader *fs);
int vk_cel_is_composite(const GfxShader *fs);               // it lights characters: the game's shader or one of ours
const GfxShader *vk_cel_with_marks(const GfxShader *fs);    // the smooth one, with materials. NULL: fs is not that
// The composite shader fs with its ambient light read from the texture bound in the environment mask's place, per pixel,
// instead of the vertex shader's one colour. NULL: fs has another shape than the known ones
const GfxShader *vk_cel_with_ambient(const GfxShader *fs);
