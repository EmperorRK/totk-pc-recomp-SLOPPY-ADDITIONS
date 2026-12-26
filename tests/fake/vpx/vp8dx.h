#pragma once
#include "vpx_decoder.h"
enum { VP9D_SET_ROW_MT = 1 };
vpx_codec_iface_t *vpx_codec_vp9_dx(void);
