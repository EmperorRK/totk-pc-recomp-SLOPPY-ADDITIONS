// The Vulkan format of each NVN texture format. Most of NVN's numbers follow a pattern, and so do Vulkan's: the plain
// colour formats come in blocks of twelve (8, 16 and 32 bit, each with its number types), the ASTC sizes in one order
// on both sides. Those are worked out; the rest is a table.
#include <string.h>

#include "tex.h"

enum {
    PLAIN = 0x01, PLAIN_END = 0x31,      // R, RG, RGB, RGBA: 12 formats each
    AS_FLOAT = 0x51, AS_FLOAT_END = 0x69,   // integers a shader reads as floats
    PLAIN_X = 0x6D, PLAIN_X_END = 0x79,  // RGBA again, alpha reads as 1
    ASTC = 0x79, ASTC_SRGB = 0x87, ASTC_END = 0x95,
    LAST = 0x9C
};

// ---- the plain formats
static VkFormat plain(int comps, unsigned i) {   // i: place in the block of twelve
    // Vulkan has seven number types per 8- and 16-bit layout, three per 32-bit one, and an sRGB one after the 8-bit ones
    static const VkFormat unorm8[] = {0, VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM, 0, VK_FORMAT_R8G8B8A8_UNORM},
                          unorm16[] = {0, VK_FORMAT_R16_UNORM, VK_FORMAT_R16G16_UNORM, 0, VK_FORMAT_R16G16B16A16_UNORM},
                          uint32[] = {0, VK_FORMAT_R32_UINT, VK_FORMAT_R32G32_UINT, 0, VK_FORMAT_R32G32B32A32_UINT};
    enum { UNORM, SNORM, UINT = 4, SINT, FLOAT };
    static const struct { uint8_t bits, type; } at[12] = {{8, UNORM}, {8, SNORM}, {8, UINT}, {8, SINT}, {16, FLOAT}, {16, UNORM},
                                                         {16, SNORM}, {16, UINT}, {16, SINT}, {32, FLOAT}, {32, UINT}, {32, SINT}};
    const unsigned t = at[i].type;
    return at[i].bits == 8 ? unorm8[comps] + t : at[i].bits == 16 ? unorm16[comps] + t : uint32[comps] + (t - UINT);
}

// ---- the others
// The 16-bit packed formats need care: NVN names the components from the lowest bit up, Vulkan from the highest down,
// so NVN's RGB565 is Vulkan's B5G6R5. Where Vulkan has only another order, order[] says which of the image's components
// holds R, G, B and A, and the view's swizzle puts them right. Sampling is then exact; rendering into such an image
// would store its components swapped, which no pass of the game does.
enum { R = NVN_TEXTURE_SWIZZLE_R, G = NVN_TEXTURE_SWIZZLE_G, B = NVN_TEXTURE_SWIZZLE_B, A = NVN_TEXTURE_SWIZZLE_A };
typedef struct {
    VkFormat vk;
    uint8_t opaque;              // an X format: alpha reads as 1
    uint8_t order[4];            // see above; all 0: as NVN's
    VkFormat every;              // every device has this one, for those without vk (0: every device has vk)
    uint8_t every_order[4];
} Other;

static const char packed16[] = "16-bit packed format, NVN counts its components from the lowest bit";

static const Other others[LAST + 1] = {
    [0x31] = {VK_FORMAT_S8_UINT}, [0x32] = {VK_FORMAT_D16_UNORM}, [0x33] = {VK_FORMAT_D32_SFLOAT}, [0x34] = {VK_FORMAT_D32_SFLOAT},
    [0x35] = {VK_FORMAT_D32_SFLOAT_S8_UINT}, [0x36] = {VK_FORMAT_D32_SFLOAT_S8_UINT},
    [0x37] = {VK_FORMAT_R8G8B8A8_SRGB, .opaque = 1}, [0x38] = {VK_FORMAT_R8G8B8A8_SRGB},
    [0x39] = {VK_FORMAT_A4B4G4R4_UNORM_PACK16, .every = VK_FORMAT_B4G4R4A4_UNORM_PACK16, .every_order = {A, R, G, B}},   // RGBA4
    // RGB5X1, RGB5A1: the exact format needs VK_KHR_maintenance5. The terrain's normal map is one: with R and B taken
    // the wrong way round, the ground's textures stretch along one axis.
    [0x3A] = {VK_FORMAT_A1R5G5B5_UNORM_PACK16, .opaque = 1, .order = {B, G, R, A}},
    [0x3B] = {VK_FORMAT_A1R5G5B5_UNORM_PACK16, .order = {B, G, R, A}},
    [0x3C] = {VK_FORMAT_B5G6R5_UNORM_PACK16, .every = VK_FORMAT_R5G6B5_UNORM_PACK16, .every_order = {B, G, R, A}},   // RGB565
    [0x3D] = {VK_FORMAT_A2B10G10R10_UNORM_PACK32}, [0x3E] = {VK_FORMAT_A2B10G10R10_UINT_PACK32},
    [0x3F] = {VK_FORMAT_B10G11R11_UFLOAT_PACK32}, [0x40] = {VK_FORMAT_E5B9G9R9_UFLOAT_PACK32},
    [0x41] = {VK_FORMAT_BC1_RGB_UNORM_BLOCK}, [0x42] = {VK_FORMAT_BC1_RGBA_UNORM_BLOCK}, [0x43] = {VK_FORMAT_BC2_UNORM_BLOCK},
    [0x44] = {VK_FORMAT_BC3_UNORM_BLOCK}, [0x45] = {VK_FORMAT_BC1_RGB_SRGB_BLOCK}, [0x46] = {VK_FORMAT_BC1_RGBA_SRGB_BLOCK},
    [0x47] = {VK_FORMAT_BC2_SRGB_BLOCK}, [0x48] = {VK_FORMAT_BC3_SRGB_BLOCK}, [0x49] = {VK_FORMAT_BC4_UNORM_BLOCK},
    [0x4A] = {VK_FORMAT_BC4_SNORM_BLOCK}, [0x4B] = {VK_FORMAT_BC5_UNORM_BLOCK}, [0x4C] = {VK_FORMAT_BC5_SNORM_BLOCK},
    [0x4D] = {VK_FORMAT_BC7_UNORM_BLOCK}, [0x4E] = {VK_FORMAT_BC7_SRGB_BLOCK}, [0x4F] = {VK_FORMAT_BC6H_SFLOAT_BLOCK},
    [0x50] = {VK_FORMAT_BC6H_UFLOAT_BLOCK},
    [0x69] = {VK_FORMAT_A2B10G10R10_SNORM_PACK32}, [0x6A] = {VK_FORMAT_A2B10G10R10_SINT_PACK32},
    // the B-first formats: BGR565, BGR5X1, BGR5A1, A1BGR5, BGRX8, BGRA8 and the last two in sRGB
    [0x95] = {VK_FORMAT_R5G6B5_UNORM_PACK16}, [0x96] = {VK_FORMAT_A1R5G5B5_UNORM_PACK16, .opaque = 1},
    [0x97] = {VK_FORMAT_A1R5G5B5_UNORM_PACK16}, [0x98] = {VK_FORMAT_R5G5B5A1_UNORM_PACK16}, [0x99] = {VK_FORMAT_B8G8R8A8_UNORM},
    [0x9A] = {VK_FORMAT_B8G8R8A8_UNORM}, [0x9B] = {VK_FORMAT_B8G8R8A8_SRGB}, [0x9C] = {VK_FORMAT_B8G8R8A8_SRGB},
};

static int is_packed16(int f) { return (f >= 0x39 && f <= 0x3C) || (f >= 0x95 && f <= 0x98); }

int tex_vk_format_supported(const TexVkFormat *f) {
    const VkCtx *c = vk_ctx();
    VkFormatProperties p = {0};
    if (!c || !f->vk) return 0;
    vkGetPhysicalDeviceFormatProperties(c->phys, f->vk, &p);
    return !(f->need & ~p.optimalTilingFeatures);
}

// ---- ASTC: sampled as it is where the device can, else decoded on upload (vk_astc.c, or tex_astc.c on the CPU)
static void astc(int f, TexVkFormat *o) {
    static const uint8_t size[ASTC_SRGB - ASTC][2] = {{4, 4}, {5, 4}, {5, 5}, {6, 5}, {6, 6}, {8, 5}, {8, 6}, {8, 8}, {10, 5}, {10, 6},
                                                      {10, 8}, {10, 10}, {12, 10}, {12, 12}};
    const int srgb = f >= ASTC_SRGB, i = f - (srgb ? ASTC_SRGB : ASTC);
    o->ideal = VK_FORMAT_ASTC_4x4_UNORM_BLOCK + 2 * i + srgb;
    if (vk_astc_native(o->ideal)) {
        o->vk = o->ideal;
        o->note = "ASTC as it is";
        return;
    }
    o->astc_bw = size[i][0], o->astc_bh = size[i][1], o->astc_srgb = (uint8_t)srgb;
    o->astc_bc = vk_astc_bc() != 0;
    if (o->astc_bc) o->vk = srgb ? VK_FORMAT_BC3_SRGB_BLOCK : VK_FORMAT_BC3_UNORM_BLOCK;
    else o->vk = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    o->note = o->astc_bc ? "the device cannot sample ASTC: decoded and packed as BC3 (TOTK_ASTC_BC)"
                         : "the device cannot sample ASTC: decoded to RGBA8 (TOTK_ASTC)";
}

static void depth_stencil(int f, TexVkFormat *o) {
    if (f < 0x31 || f > 0x36) return;
    o->depth = f != 0x31;
    o->stencil = f == 0x31 || f >= 0x35;
    o->need |= VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
    // The 24-bit depths: many devices have none, and 32-bit float holds every 24-bit value, so it is taken everywhere
    if (f == 0x33) o->note = "DEPTH24 is kept as D32_SFLOAT";
    if (f == 0x35) o->note = "DEPTH24_STENCIL8 is kept as D32_SFLOAT_S8_UINT", o->ideal = VK_FORMAT_D24_UNORM_S8_UINT;
}

int tex_vk_format(int f, TexVkFormat *o) {
    *o = (TexVkFormat){.need = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT};
    if (f >= PLAIN && f < PLAIN_END) {
        const int comps = 1 + (f - PLAIN) / 12;
        o->expand_rgb = comps == 3;
        o->vk = o->ideal = plain(comps == 3 ? 4 : comps, (unsigned)(f - PLAIN) % 12);
        if (comps == 3) o->note = "3-component format: a fourth component is added on upload";
    } else if (f >= PLAIN_X && f < PLAIN_X_END) {
        o->alpha_one = 1;
        o->vk = o->ideal = plain(4, (unsigned)(f - PLAIN_X));
    } else if (f >= ASTC && f < ASTC_END) {
        astc(f, o);
    } else if (f > 0 && f <= LAST && others[f].vk) {
        const Other *t = &others[f];
        o->vk = o->ideal = t->vk;
        o->alpha_one = t->opaque;
        memcpy(o->chan, t->order, sizeof o->chan);
        if (is_packed16(f)) o->note = packed16;
        if (t->every && vk_ctx() && !tex_vk_format_supported(o)) {
            o->vk = t->every;
            memcpy(o->chan, t->every_order, sizeof o->chan);
            o->note = "16-bit packed format the device lacks: another order of the components, put right by the view";
        }
        depth_stencil(f, o);
    } else {
        o->need = 0;
        o->reason = f == 0 ? "NVN_FORMAT_NONE" : f < 0 || f > LAST ? "not an NVN format"
                                                                  : "integers read as floats: Vulkan has no such format, the shader would have to convert";
        return 0;
    }
    if (o->alpha_one && !o->note) o->note = "X format: alpha reads as 1 through the view";
    return 1;
}
