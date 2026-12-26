// Scene-stage Colour Grading (Milestone 1 — Plan C):
//   Stage 1: sdr_tonemap.frag (Game / Filmic / AgX + scene-linear exposure & WB -> 16F alias A)
//   Stage 2: scene_grade.comp (pre-HUD A->C->A compute: levels, contrast/pivot, shadows/highlights,
//            S-curve, gamma, temp/tint, sat/vib/hue/gain/mono, 3D .cube LUT, Clarity)
//   HDR:     extended hdr_tonemap.frag parity via SupportBuffer bytes 1488..1551
//   10-bit:  A2B10G10R10_UNORM + SRGB_NONLINEAR swapchain with float HUD present + dithering
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "vk.h"

typedef struct VkExec VkExec;
typedef struct VkExecTarget VkExecTarget;

// Stage 1: SDR tonemap shader swap (called from gfx_shader.c right alongside vk_hdr_shader_swap).
void vk_color_shader_swap(uint32_t **spirv, uint64_t *words);

// SupportBuffer bytes 1488..1551 (4 vec4s) for both sdr_tonemap.frag and hdr_tonemap.frag.
void vk_color_support(float out[16]);

// 16F alias A lifecycle & target/sampler substitution (scoped from tonemap draw -> next frame's G-buffer).
void vk_color_alias_begin_frame(void);
int  vk_color_alias_active(void);       // either alias side is live
int  vk_color_alias_arm(const VkTexImage *tm_src);
void vk_color_alias_rt(VkExecTarget *t);
VkImageView vk_color_alias_view(VkImage img);
int  vk_color_is_alias(VkImage img);
int  vk_color_alias_sample(const VkTexImage *tex, VkImageView *out_view, VkImage *out_img, VkFormat *out_fmt);
VkImageView vk_color_alias_sample_view(VkImageViewType vt, const uint8_t sw[4]);
int  vk_color_alias_write_target(const VkTexImage *tex, VkImage *out_img, VkFormat *out_fmt);
void vk_color_alias_get_active(const VkTexImage **src_tex, VkImageView *view, VkImage *img);
int  vk_color_alias_reading(void);
void vk_color_image_gone(const VkTexImage *tex);
void vk_color_image_gone_vk(VkImage img);

// Stage 2, the colour grade row of vk_fx_hooks (vk_pass.c): at the game's tonemap draw the target goes to the stand-in
// (1: grade at the pass end), and the pre-HUD compute grade runs when that pass ends.
struct VkFxDraw;
int vk_color_grade_draw(VkExec *ex, struct VkFxDraw *d);
void vk_color_grade_scan_draw(VkExec *s, const GfxShader *fs);
void vk_color_grade_exec(VkExec *ex);

// 10-bit SDR swapchain & present encoder (gfx_present.c).
int  vk_color_sdr10_wanted(void);
int  vk_color_sdr10_surface_format(const VkSurfaceFormatKHR *fmts, uint32_t n, VkSurfaceFormatKHR *out);
void vk_color_sdr10_set_active(int on);
int  vk_color_sdr10_active(void);
VkImage vk_color_sdr10_encode(VkCommandBuffer cb, unsigned slot, VkImage src, VkFormat fmt, const int crop[4]);
void vk_color_sdr10_to_srgb8(const uint8_t *in, uint8_t *out, size_t px, int a2r);

// Status & UI helpers (Colour tab).
int  vk_color_tonemap_matched(void);
int  vk_color_alias_ready(void);
void vk_color_lut_reload(void);
int  vk_color_lut_info(int *size, float dmin[3], float dmax[3], char *err, size_t err_cap);
int  vk_color_lut_list(char names[][128], int max_names);
int  vk_color_preset_list(char names[][128], int max_names);
int  vk_color_preset_load(const char *name);
int  vk_color_preset_save(const char *name);
int  vk_color_preset_delete(const char *name);
void vk_color_copy_sdr_to_hdr(void);
void vk_color_reset_defaults(int hdr_profile);
void vk_color_apply_builtin_preset(const char *name, int hdr_profile);
void vk_color_bypass_toggle(void);
void vk_color_look_next(void);          // the next LUT of color-luts/ (or none), with its name shown for a moment

void vk_color_grade_release(void);
