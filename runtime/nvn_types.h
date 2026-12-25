// What this port has to know about NVN, the Switch's graphics API: how many bytes the game reserves for each object, the
// plain structures it passes by address, and the numbers it uses for modes, formats and flags.
//
// The object types carry no fields: the front end keeps its own structures in that memory (nvn_obj.h) and only the size
// is an agreement with the game. A constant appears here when some file of the runtime names it.
#pragma once
#include <stdint.h>

typedef uint8_t NVNboolean;            // a register holds one in its low 8 bits, the rest is undefined
typedef uint64_t NVNbufferAddress;     // a GPU address: a pool's address plus an offset

// ---- objects the game stores: bytes reserved for each
#define NVN_OBJECT(name, bytes) typedef struct { uint8_t storage[bytes]; } name
NVN_OBJECT(NVNdeviceBuilder, 0x40);        NVN_OBJECT(NVNdevice, 0x3000);
NVN_OBJECT(NVNqueueBuilder, 0x40);         NVN_OBJECT(NVNqueue, 0x2000);
NVN_OBJECT(NVNmemoryPoolBuilder, 0x40);    NVN_OBJECT(NVNmemoryPool, 0x100);
NVN_OBJECT(NVNbufferBuilder, 0x40);        NVN_OBJECT(NVNbuffer, 0x30);
NVN_OBJECT(NVNtextureBuilder, 0x80);       NVN_OBJECT(NVNtexture, 0x80);
NVN_OBJECT(NVNsamplerBuilder, 0x60);       NVN_OBJECT(NVNsampler, 0x30);
NVN_OBJECT(NVNwindowBuilder, 0x40);        NVN_OBJECT(NVNwindow, 0x180);
NVN_OBJECT(NVNeventBuilder, 0x20);         NVN_OBJECT(NVNevent, 0x40);
NVN_OBJECT(NVNtexturePool, 0x20);          NVN_OBJECT(NVNsamplerPool, 0x20);
NVN_OBJECT(NVNcommandBuffer, 0xa0);        NVN_OBJECT(NVNprogram, 0xc0);
NVN_OBJECT(NVNsync, 0x40);
NVN_OBJECT(NVNtextureView, 0x10);          // on the game's stack, with its own data right behind it
// State objects: the game copies and compares them by value.
NVN_OBJECT(NVNblendState, 8);              NVN_OBJECT(NVNdepthStencilState, 8);
NVN_OBJECT(NVNvertexStreamState, 8);       NVN_OBJECT(NVNmultisampleState, 0x18);
NVN_OBJECT(NVNcolorState, 4);              NVN_OBJECT(NVNchannelMaskState, 4);
NVN_OBJECT(NVNpolygonState, 4);            NVN_OBJECT(NVNvertexAttribState, 4);

// ---- structures the game fills in or reads
typedef struct { int xoffset, yoffset, zoffset, width, height, depth; } NVNcopyRegion;   // texels
typedef struct { int x, y, width, height; } NVNrectangle;
typedef struct { NVNbufferAddress address; uint64_t size; } NVNbufferRange;
typedef struct { uint64_t counter, timestamp; } NVNcounterData;      // what ReportCounter writes; timestamp in GPU ticks
typedef struct { NVNbufferAddress data; const void *control; } NVNshaderData;   // one stage: code, control section
typedef struct { uint8_t layout[8]; } NVNpackagedTextureLayout;      // [0]: log2 of the block height, of the depth << 4
typedef struct { uint8_t reserved; } NVNqueueErrorInfo;

// ---- comparisons: depth, stencil, sampler and alpha test count alike
#define NVN_COMPARISONS(kind)                                                                                         \
    enum { NVN_##kind##_FUNC_NEVER = 1, NVN_##kind##_FUNC_LESS, NVN_##kind##_FUNC_EQUAL, NVN_##kind##_FUNC_LEQUAL,    \
           NVN_##kind##_FUNC_GREATER, NVN_##kind##_FUNC_NOTEQUAL, NVN_##kind##_FUNC_GEQUAL, NVN_##kind##_FUNC_ALWAYS }
NVN_COMPARISONS(DEPTH);
NVN_COMPARISONS(STENCIL);
NVN_COMPARISONS(COMPARE);
NVN_COMPARISONS(ALPHA);

// ---- fixed-function state
enum { NVN_FACE_NONE = 0, NVN_FACE_FRONT = 1, NVN_FACE_BACK = 2 };
enum { NVN_FRONT_FACE_CW = 0, NVN_FRONT_FACE_CCW = 1 };
enum { NVN_POLYGON_MODE_FILL = 2 };
enum { NVN_STENCIL_OP_KEEP = 1 };
enum { NVN_LOGIC_OP_COPY = 3 };
enum { NVN_BLEND_EQUATION_ADD = 1, NVN_BLEND_EQUATION_REVERSE_SUB = 3 };
enum { NVN_BLEND_FUNC_ZERO = 1, NVN_BLEND_FUNC_ONE = 2, NVN_BLEND_FUNC_SRC_ALPHA = 5,
       NVN_BLEND_FUNC_ONE_MINUS_SRC_ALPHA = 6, NVN_BLEND_FUNC_SRC1_COLOR = 16, NVN_BLEND_FUNC_ONE_MINUS_SRC1_ALPHA = 19 };
enum { NVN_DEPTH_MODE_NEAR_IS_MINUS_W = 0 };

// ---- drawing
enum { NVN_DRAW_PRIMITIVE_POINTS, NVN_DRAW_PRIMITIVE_LINES, NVN_DRAW_PRIMITIVE_LINE_LOOP, NVN_DRAW_PRIMITIVE_LINE_STRIP,
       NVN_DRAW_PRIMITIVE_TRIANGLES, NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP, NVN_DRAW_PRIMITIVE_TRIANGLE_FAN,
       NVN_DRAW_PRIMITIVE_QUADS, NVN_DRAW_PRIMITIVE_QUAD_STRIP, NVN_DRAW_PRIMITIVE_POLYGON,
       NVN_DRAW_PRIMITIVE_LINES_ADJACENCY, NVN_DRAW_PRIMITIVE_LINE_STRIP_ADJACENCY,
       NVN_DRAW_PRIMITIVE_TRIANGLES_ADJACENCY, NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP_ADJACENCY, NVN_DRAW_PRIMITIVE_PATCHES };
enum { NVN_INDEX_TYPE_UNSIGNED_BYTE, NVN_INDEX_TYPE_UNSIGNED_SHORT, NVN_INDEX_TYPE_UNSIGNED_INT };
enum { NVN_SHADER_STAGE_VERTEX = 0, NVN_SHADER_STAGE_FRAGMENT = 1, NVN_SHADER_STAGE_COMPUTE = 5 };

// ---- textures and samplers
enum { NVN_TEXTURE_TARGET_1D, NVN_TEXTURE_TARGET_2D, NVN_TEXTURE_TARGET_3D, NVN_TEXTURE_TARGET_1D_ARRAY,
       NVN_TEXTURE_TARGET_2D_ARRAY, NVN_TEXTURE_TARGET_2D_MULTISAMPLE, NVN_TEXTURE_TARGET_2D_MULTISAMPLE_ARRAY,
       NVN_TEXTURE_TARGET_RECTANGLE, NVN_TEXTURE_TARGET_CUBEMAP, NVN_TEXTURE_TARGET_CUBEMAP_ARRAY,
       NVN_TEXTURE_TARGET_BUFFER };
enum { NVN_TEXTURE_FLAGS_DISPLAY = 1 << 0, NVN_TEXTURE_FLAGS_IMAGE = 1 << 2, NVN_TEXTURE_FLAGS_COMPRESSIBLE = 1 << 3,
       NVN_TEXTURE_FLAGS_LINEAR = 1 << 4, NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET = 1 << 6,
       NVN_TEXTURE_FLAGS_ADAPTIVE_ZCULL = 1 << 7, NVN_TEXTURE_FLAGS_DEPTH16_PREFER_FAST_CLEAR = 1 << 8,
       NVN_TEXTURE_FLAGS_MINIMAL_LAYOUT = 1 << 9, NVN_TEXTURE_FLAGS_ZCULL_SUPPORT_STENCIL = 1 << 10 };
enum { NVN_TEXTURE_SWIZZLE_ZERO, NVN_TEXTURE_SWIZZLE_ONE, NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_G,
       NVN_TEXTURE_SWIZZLE_B, NVN_TEXTURE_SWIZZLE_A };
enum { NVN_TEXTURE_DEPTH_STENCIL_MODE_DEPTH, NVN_TEXTURE_DEPTH_STENCIL_MODE_STENCIL };
enum { NVN_MIN_FILTER_NEAREST, NVN_MIN_FILTER_LINEAR, NVN_MIN_FILTER_NEAREST_MIPMAP_NEAREST,
       NVN_MIN_FILTER_LINEAR_MIPMAP_NEAREST, NVN_MIN_FILTER_NEAREST_MIPMAP_LINEAR, NVN_MIN_FILTER_LINEAR_MIPMAP_LINEAR };
enum { NVN_MAG_FILTER_NEAREST, NVN_MAG_FILTER_LINEAR };
enum { NVN_WRAP_MODE_CLAMP, NVN_WRAP_MODE_REPEAT, NVN_WRAP_MODE_MIRROR_CLAMP, NVN_WRAP_MODE_MIRROR_CLAMP_TO_EDGE,
       NVN_WRAP_MODE_MIRROR_CLAMP_TO_BORDER, NVN_WRAP_MODE_CLAMP_TO_BORDER, NVN_WRAP_MODE_MIRRORED_REPEAT,
       NVN_WRAP_MODE_CLAMP_TO_EDGE };
enum { NVN_SAMPLER_REDUCTION_AVERAGE, NVN_SAMPLER_REDUCTION_MIN, NVN_SAMPLER_REDUCTION_MAX };
enum { NVN_COPY_FLAGS_LINEAR_FILTER_BIT = 1 };

// ---- pools, syncs, events, counters, windows
enum { NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS = 1 << 0, NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED = 1 << 1,
       NVN_MEMORY_POOL_FLAGS_CPU_CACHED = 1 << 2, NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS = 1 << 3,
       NVN_MEMORY_POOL_FLAGS_GPU_CACHED = 1 << 5, NVN_MEMORY_POOL_FLAGS_PHYSICAL = 1 << 8,
       NVN_MEMORY_POOL_FLAGS_VIRTUAL = 1 << 9 };
enum { NVN_COMMAND_BUFFER_MEMORY_EVENT_OUT_OF_COMMAND_MEMORY, NVN_COMMAND_BUFFER_MEMORY_EVENT_OUT_OF_CONTROL_MEMORY };
enum { NVN_SYNC_CONDITION_ALL_GPU_COMMANDS_COMPLETE = 0 };
enum { NVN_SYNC_WAIT_RESULT_ALREADY_SIGNALED, NVN_SYNC_WAIT_RESULT_CONDITION_SATISFIED, NVN_SYNC_WAIT_RESULT_TIMEOUT_EXPIRED };
enum { NVN_EVENT_SIGNAL_MODE_WRITE, NVN_EVENT_SIGNAL_MODE_ADD };
enum { NVN_EVENT_SIGNAL_LOCATION_TOP = 0, NVN_EVENT_SIGNAL_LOCATION_BOTTOM = 2 };
enum { NVN_COUNTER_TYPE_TIMESTAMP, NVN_COUNTER_TYPE_SAMPLES_PASSED };
enum { NVN_QUEUE_GET_ERROR_RESULT_GPU_NO_ERROR = 0 };
enum { NVN_WINDOW_ACQUIRE_TEXTURE_RESULT_SUCCESS = 0 };

// ---- formats named in the code; nvn_tex.c knows the texel size of every one, vk_formats.c its Vulkan format
enum { NVN_FORMAT_NONE = 0x00, NVN_FORMAT_RG16F = 0x11, NVN_FORMAT_RGB16F = 0x1d, NVN_FORMAT_RGBA8 = 0x25,
       NVN_FORMAT_RGBA8UI = 0x27, NVN_FORMAT_RGBA8I = 0x28, NVN_FORMAT_RGBA32F = 0x2e, NVN_FORMAT_RGBA32UI = 0x2f,
       NVN_FORMAT_RGBA32I = 0x30, NVN_FORMAT_DEPTH16 = 0x32, NVN_FORMAT_DEPTH32F = 0x34,
       NVN_FORMAT_DEPTH24_STENCIL8 = 0x35, NVN_FORMAT_DEPTH32F_STENCIL8 = 0x36, NVN_FORMAT_RGBX8_SRGB = 0x37,
       NVN_FORMAT_RGBA8_SRGB = 0x38, NVN_FORMAT_RGBA_DXT5_SRGB = 0x48, NVN_FORMAT_RGB10A2SN = 0x69,
       NVN_FORMAT_RGBX8 = 0x6d, NVN_FORMAT_BGRX8 = 0x99, NVN_FORMAT_BGRA8 = 0x9a, NVN_FORMAT_BGRX8_SRGB = 0x9b,
       NVN_FORMAT_BGRA8_SRGB = 0x9c };
