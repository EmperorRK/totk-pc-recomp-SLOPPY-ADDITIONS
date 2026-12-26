// Stands in for libvpx in tests/movie_test.c, which has its own decoder.
#pragma once
#include <stdint.h>
typedef enum { VPX_CODEC_OK, VPX_CODEC_ERROR } vpx_codec_err_t;
typedef enum { VPX_IMG_FMT_NONE, VPX_IMG_FMT_I420, VPX_IMG_FMT_I444 } vpx_img_fmt_t;
typedef struct { vpx_img_fmt_t fmt; unsigned d_w, d_h; unsigned char *planes[4]; int stride[4]; } vpx_image_t;
typedef struct { int opened, at; const uint8_t *data; vpx_image_t image; } vpx_codec_ctx_t;
typedef struct { unsigned threads, w, h; } vpx_codec_dec_cfg_t;
typedef const void *vpx_codec_iter_t;
typedef const void vpx_codec_iface_t;
vpx_codec_err_t vpx_codec_dec_init(vpx_codec_ctx_t *, vpx_codec_iface_t *, const vpx_codec_dec_cfg_t *, long flags);
vpx_codec_err_t vpx_codec_decode(vpx_codec_ctx_t *, const uint8_t *data, unsigned bytes, void *, long);
vpx_image_t *vpx_codec_get_frame(vpx_codec_ctx_t *, vpx_codec_iter_t *);
vpx_codec_err_t vpx_codec_destroy(vpx_codec_ctx_t *);
vpx_codec_err_t vpx_codec_control(vpx_codec_ctx_t *, int, int);
const char *vpx_codec_error_detail(vpx_codec_ctx_t *);
const char *vpx_codec_err_to_string(vpx_codec_err_t);
const char *vpx_codec_version_str(void);
