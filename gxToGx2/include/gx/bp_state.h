/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Shadow of the GX blitting processor (BP) registers that decide how a
 *        draw is shaded: textures, TEV, blending, depth and alpha test.
 *
 * BP registers are loaded with FIFO command 0x61: an 8-bit address and a
 * 24-bit value. The shadow keeps every register's raw value, applies the BP
 * write mask (register 0xFE, which limits the next write to its set bits),
 * and splits the TEV colour registers 0xE0-0xE7, which carry either a colour
 * register or a konst colour depending on bit 23.
 *
 * The accessors decode the raw values into plain structs a renderer can use
 * without knowing GX bit layouts. Bit layouts follow Dolphin's
 * `VideoCommon/BPMemory.h` and libogc's `gx.c`, which agree with YAGCD.
 *
 * TLUT loads (BP 0x64/0x65) copy guest memory into texture memory (TMEM). The
 * shadow records the parameters of the last load and counts loads; copying
 * the bytes is left to a caller with memory access.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/** Number of TEV stages. */
#define GX_TEV_STAGES 16u
/** Number of texture maps (bound textures). */
#define GX_TEXMAPS 8u
/** Number of TEV colour registers, and of konst colours. */
#define GX_TEV_REGISTERS 4u
/** Number of TEV swap tables. */
#define GX_TEV_SWAP_TABLES 4u

/** BP register numbers the shadow interprets. */
enum {
   GX_BP_GEN_MODE = 0x00,
   GX_BP_SCISSOR_TOP_LEFT = 0x20,     /**< y in bits 0-10, x in bits 12-22. */
   GX_BP_SCISSOR_BOTTOM_RIGHT = 0x21, /**< The last pixel inside, likewise. */
   GX_BP_LINE_POINT_SIZE = 0x22, /**< Line width, bits 0-7; point size, 8-15. */
   GX_BP_TEV_ORDER0 = 0x28,   /**< 0x28-0x2F: two stages each. */
   GX_BP_Z_MODE = 0x40,
   GX_BP_BLEND_MODE = 0x41,
   GX_BP_DST_ALPHA = 0x42,    /**< Fixed destination alpha: value, bits 0-7; on, bit 8. */
   GX_BP_PE_CONTROL = 0x43,   /**< EFB pixel format (bits 0-2), early depth. */
   GX_BP_EFB_TOP_LEFT = 0x49, /**< Copy source x/y, 10 bits each. */
   GX_BP_EFB_SIZE = 0x4A,     /**< Copy source width-1/height-1, 10 bits each. */
   GX_BP_EFB_DEST = 0x4B,     /**< Copy destination address >> 5. */
   GX_BP_EFB_STRIDE = 0x4D,   /**< Copy destination stride. */
   GX_BP_EFB_Y_SCALE = 0x4E,  /**< Copy vertical scale: 256 / scale, 9 bits. */
   GX_BP_EFB_CLEAR_AR = 0x4F, /**< Clear colour, alpha/red. */
   GX_BP_EFB_CLEAR_GB = 0x50, /**< Clear colour, green/blue. */
   GX_BP_EFB_CLEAR_Z = 0x51,  /**< Clear depth. */
   GX_BP_COPY_EXECUTE = 0x52, /**< EFB copy trigger and format. */
   GX_BP_SCISSOR_OFFSET = 0x59, /**< x in bits 0-9, y in 10-19; pixels / 2. */
   GX_BP_TLUT_SOURCE = 0x64,  /**< LOADTLUT0: source address >> 5. */
   GX_BP_TLUT_LOAD = 0x65,    /**< LOADTLUT1: TMEM offset and size; starts the load. */
   GX_BP_TEX_INVALIDATE = 0x66, /**< Texels held in TMEM are stale (GX_InvalidateTexAll). */
   GX_BP_TEX_MODE0 = 0x80,    /**< 0x80-0x83, then 0xA0-0xA3 for maps 4-7. */
   GX_BP_TEX_MODE1 = 0x84,
   GX_BP_TEX_IMAGE0 = 0x88,   /**< Width, height, format. */
   GX_BP_TEX_IMAGE1 = 0x8C,   /**< Even-LOD TMEM layout. */
   GX_BP_TEX_IMAGE2 = 0x90,   /**< Odd-LOD TMEM layout. */
   GX_BP_TEX_IMAGE3 = 0x94,   /**< Image address >> 5. */
   GX_BP_TEX_TLUT = 0x98,     /**< TLUT TMEM offset and format. */
   GX_BP_TEV_COLOR_ENV0 = 0xC0, /**< 0xC0 + 2n: colour combiner of stage n. */
   GX_BP_TEV_ALPHA_ENV0 = 0xC1, /**< 0xC1 + 2n: alpha combiner of stage n. */
   GX_BP_TEV_REGISTER0 = 0xE0, /**< 0xE0 + 2n: RA, 0xE1 + 2n: BG of register n. */
   GX_BP_FOG_RANGE = 0xE8,    /**< 0xE8-0xED: centre and on; then two factors each. */
   GX_BP_FOG_A = 0xEE,        /**< The upper 20 bits of a float. */
   GX_BP_FOG_B_MAGNITUDE = 0xEF,
   GX_BP_FOG_B_SHIFT = 0xF0,
   GX_BP_FOG_C = 0xF1,        /**< Likewise 20 bits; projection, bit 20; type, 21-23. */
   GX_BP_FOG_COLOR = 0xF2,
   GX_BP_ALPHA_COMPARE = 0xF3,
   GX_BP_Z_TEXTURE_BIAS = 0xF4,
   GX_BP_Z_TEXTURE = 0xF5,    /**< Type, bits 0-1; operation, bits 2-3. */
   GX_BP_TEV_KSEL0 = 0xF6,    /**< 0xF6-0xFD: swap tables and konst selects. */
   GX_BP_MASK = 0xFE
};

/** Number of BP registers. */
#define GX_BP_REGISTER_COUNT 256u

/** Shadow of the BP registers. */
typedef struct gx_bp_state
{
   uint32_t regs[GX_BP_REGISTER_COUNT]; /**< Raw 24-bit values after the mask. */
   uint32_t mask;   /**< Write mask for the next load; 0xFFFFFF when none. */
   /** TEV colour registers, RGBA, 11-bit signed: index 0 is PREV, 1-3 are
    *  REG0-REG2 (libogc GX_TEVPREV..GX_TEVREG2). Loaded through 0xE0-0xE7
    *  with bit 23 clear. */
   int16_t tev_registers[GX_TEV_REGISTERS][4];
   /** Konst colours K0-K3, RGBA, loaded through 0xE0-0xE7 with bit 23 set. */
   int16_t tev_konst[GX_TEV_REGISTERS][4];
   uint32_t tlut_loads; /**< Number of TLUT loads (BP 0x65 writes). */
} gx_bp_state;

/** GEN_MODE: counts of the active pipeline units. */
typedef struct gx_gen_mode
{
   uint8_t texgens;        /**< Texture coordinates generated, 0-8. */
   uint8_t color_channels; /**< Lit colour channels, 0-2. */
   uint8_t tev_stages;     /**< Active TEV stages, 1-16. */
   uint8_t cull_mode;      /**< 0 none, 1 back, 2 front, 3 all (GX encoding). */
   uint8_t indirect_stages; /**< Indirect texture stages, 0-4. */
} gx_gen_mode;

/** One TEV combiner (colour or alpha half of a stage). */
typedef struct gx_tev_combiner
{
   uint8_t a;           /**< Input selectors (GX_CC_* or GX_CA_* values) ... */
   uint8_t b;
   uint8_t c;
   uint8_t d;           /**< ... computing d + lerp(a, b, c), biased and scaled. */
   uint8_t bias;        /**< 0 zero, 1 +0.5, 2 -0.5, 3 compare mode. */
   bool subtract;       /**< Subtract instead of add (or the compare op bit). */
   bool clamp;          /**< Clamp the result to 0..1. */
   uint8_t scale;       /**< 0 x1, 1 x2, 2 x4, 3 x0.5 (or the compare type). */
   uint8_t dest;        /**< Output register: 0 PREV, 1-3 REG0-REG2. */
} gx_tev_combiner;

/** Everything one TEV stage needs. */
typedef struct gx_tev_stage
{
   gx_tev_combiner color;
   gx_tev_combiner alpha;
   uint8_t ras_swap;      /**< Swap table for the rasterized colour. */
   uint8_t tex_swap;      /**< Swap table for the texture colour. */
   uint8_t texmap;        /**< Texture map sampled (0-7). */
   uint8_t texcoord;      /**< Texture coordinate used (0-7). */
   bool texture_enabled;  /**< Whether the stage samples a texture at all. */
   uint8_t channel;       /**< Rasterized colour: 0 COLOR0A0, 1 COLOR1A1, ... 7 zero. */
   uint8_t konst_color;   /**< GX_KCOLOR_SEL value. */
   uint8_t konst_alpha;   /**< GX_KALPHA_SEL value. */
} gx_tev_stage;

/** One bound texture map. */
typedef struct gx_texture_map
{
   uint32_t address;     /**< Physical guest address of the image. */
   uint16_t width;       /**< Texels, 1-1024. */
   uint16_t height;      /**< Texels, 1-1024. */
   uint8_t format;       /**< #gx_texture_format. */
   uint8_t wrap_s;       /**< 0 clamp, 1 repeat, 2 mirror. */
   uint8_t wrap_t;
   uint8_t mag_filter;   /**< 0 near, 1 linear. */
   uint8_t min_filter;   /**< 0 near, 1 linear. */
   uint8_t mip_filter;   /**< Between levels: 0 only the first, 1 nearest, 2 linear. */
   uint8_t min_lod;      /**< Fixed point 4.4. */
   uint8_t max_lod;      /**< Fixed point 4.4. */
   int8_t lod_bias;      /**< Added to the level, in 1/32. */
   uint8_t anisotropy;   /**< Most samples along a slope: 0 one, 1 two, 2 four. */
   uint32_t tlut_offset; /**< TLUT byte offset in TMEM (relative to the TLUT region). */
   uint8_t tlut_format;  /**< #gx_tlut_format. */
   /** Which palette was there when a frame builder made the draw
    *  (gx/palettes.h); 0 if unknown, or for a format without one. */
   uint32_t palette;
} gx_texture_map;

/** Parameters of a TLUT load into TMEM. */
typedef struct gx_tlut_load
{
   uint32_t source;      /**< Physical guest address of the palette. */
   uint32_t tmem_offset; /**< Byte offset in TMEM (TLUT units of 512 bytes). */
   uint32_t size;        /**< Bytes copied. */
} gx_tlut_load;

/** One EFB copy: presentation to the XFB or a region copied to a texture. */
typedef struct gx_efb_copy
{
   uint16_t src_x;        /**< Source left in EFB pixels. */
   uint16_t src_y;        /**< Source top in EFB pixels. */
   uint16_t width;        /**< Source width in pixels, at least 1. */
   uint16_t height;       /**< Source height in pixels, at least 1. */
   uint32_t dest_address; /**< Destination physical address. */
   uint32_t dest_stride;  /**< Raw destination stride from BP 0x4D. */
   uint32_t clear_ar;     /**< Clear colour alpha/red bytes. */
   uint32_t clear_gb;     /**< Clear colour green/blue bytes. */
   uint32_t clear_z;      /**< Clear depth. */
   uint32_t draw_index;   /**< Draws emitted before the copy (frame builder). */
   uint8_t pixel_format;  /**< EFB copy target format (GX_CTF_*). */
   uint8_t efb_format;    /**< EFB pixel format (GX_PF_*): 1 is RGBA6, the one with alpha. */
   uint8_t gamma;         /**< Gamma correction mode. */
   uint8_t frame_to_field;/**< 0 progressive, 2 even, 3 odd. */
   bool clamp_top;        /**< Clamp the top edge while copying. */
   bool clamp_bottom;     /**< Clamp the bottom edge. */
   bool half_scale;       /**< Box filter and halve the source. */
   bool scale_invert;     /**< Vertical scaling enabled. */
   bool clear;            /**< Clear the EFB after the copy. */
   bool to_xfb;           /**< Destination is the external framebuffer. */
   bool intensity_fmt;    /**< Destination is an intensity format. */
   bool auto_conv;        /**< Automatic format conversion. */
} gx_efb_copy;

/** Blending, logic op and frame buffer write mask (BP 0x41). */
typedef struct gx_blend_mode
{
   bool blend;          /**< Blending enabled. */
   bool logic_op;       /**< Logic op enabled. */
   bool color_update;   /**< RGB writes enabled. */
   bool alpha_update;   /**< Alpha writes enabled. */
   bool subtract;       /**< Subtractive blending. */
   uint8_t source;      /**< GX_BL_* source factor. */
   uint8_t destination; /**< GX_BL_* destination factor. */
   uint8_t logic;       /**< GX_LO_* operation. */
} gx_blend_mode;

/** The alpha stored instead of a pixel's own (BP 0x42, GX_SetDstAlpha). */
typedef struct gx_dst_alpha
{
   bool enable;
   uint8_t value;       /**< 0 unless enabled. */
} gx_dst_alpha;

/** The raw fog registers (BP 0xE8-0xF2), all zero without fog. What they mean
 *  to a shader is worked out in gx_tev_uniforms_from_state(). */
typedef struct gx_fog
{
   uint32_t range[6];    /**< Range adjustment; zero when it is off. */
   uint32_t a;
   uint32_t b_magnitude;
   uint32_t b_shift;
   uint32_t c;           /**< With the projection and the type. */
   uint32_t color;
} gx_fog;

/** Depth from the texture of the last stage that has one (BP 0xF4, 0xF5). All
 *  zero when it would change nothing. */
typedef struct gx_z_texture
{
   uint8_t op;           /**< 0 none, 1 added to the pixel's depth, 2 instead of it. */
   uint8_t type;         /**< 0 8 bits, 1 16 bits, 2 24 bits. */
   bool depth;           /**< The depth test and buffer use it, not only fog. */
   uint32_t bias;        /**< Added too. */
} gx_z_texture;

/** The EFB, which the scissor box is limited to. */
#define GX_BP_EFB_WIDTH 640
#define GX_BP_EFB_HEIGHT 528

/** The part of the EFB a draw may change (BP 0x20, 0x21, 0x59), in EFB
 *  pixels. Without width or height it changes nothing. */
typedef struct gx_scissor
{
   uint16_t x, y, width, height;
} gx_scissor;

/** Line and point sizes (BP 0x22), in sixths of an EFB pixel. */
typedef struct gx_sizes
{
   uint8_t line;
   uint8_t point;
} gx_sizes;

/** One EFB pixel in the units of #gx_sizes. */
#define GX_SIZE_PIXEL 6u

/** Depth test (BP 0x40). */
typedef struct gx_z_mode
{
   bool test;      /**< Depth test enabled. */
   uint8_t func;   /**< GX_NEVER..GX_ALWAYS (0-7). */
   bool update;    /**< Depth writes enabled. */
} gx_z_mode;

/** Alpha test (BP 0xF3). */
typedef struct gx_alpha_compare
{
   uint8_t ref0;          /**< Reference value of the first comparison. */
   uint8_t ref1;          /**< Reference value of the second comparison. */
   uint8_t comp0;         /**< GX_NEVER..GX_ALWAYS. */
   uint8_t comp1;
   uint8_t logic;         /**< 0 AND, 1 OR, 2 XOR, 3 XNOR. */
} gx_alpha_compare;

/**
 * Reset to power-on state: no pending mask and all registers zero, but for the
 * scissor and the line and point sizes. Those start as GX_Init() sets them,
 * the whole EFB and one pixel, for command streams that never do.
 */
void
gx_bp_reset(gx_bp_state *state);

/**
 * Apply one BP load.
 *
 * @param state    Shadow to update.
 * @param address  BP register (top byte of the 0x61 command word).
 * @param value    Value (low 24 bits of the command word; upper bits ignored).
 *
 * @return true if the load was a TLUT load (BP 0x65), whose parameters
 *         gx_bp_tlut_load() then describes; false otherwise or for NULL.
 */
bool
gx_bp_load(gx_bp_state *state, uint8_t address, uint32_t value);

/** Decode the fog. @return false for NULL arguments. */
bool
gx_bp_fog(const gx_bp_state *state, gx_fog *out);

/** Fog type of a #gx_fog: 0 none, 2 linear, 4-7 exponential ones. */
unsigned
gx_fog_type(const gx_fog *fog);

/**
 * Decode the depth texture. With the depth test before texturing
 * (GX_SetZCompLoc) or without one, it changes only what fog sees.
 *
 * @return false for NULL arguments.
 */
bool
gx_bp_z_texture(const gx_bp_state *state, gx_z_texture *out);

/** Whether the EFB has an alpha channel (BP 0x43): only RGBA6_Z24 has. */
bool
gx_bp_efb_has_alpha(const gx_bp_state *state);

/**
 * Decode how pixels are mixed into the EFB as it is set up: gx_bp_blend_mode()
 * and the fixed alpha. Without an alpha channel nothing is stored there and
 * blending finds 1 in it.
 *
 * @return false for NULL arguments.
 */
bool
gx_bp_pixel_output(const gx_bp_state *state, gx_blend_mode *blend, gx_dst_alpha *dst_alpha);

/** Decode GEN_MODE. @return false for NULL arguments. */
bool
gx_bp_gen_mode(const gx_bp_state *state, gx_gen_mode *out);

/**
 * Decode one TEV stage: combiners, order (texture and colour inputs), swap
 * tables and konst selects.
 *
 * @return false for NULL arguments or @p stage >= #GX_TEV_STAGES.
 */
bool
gx_bp_tev_stage(const gx_bp_state *state, unsigned stage, gx_tev_stage *out);

/**
 * Decode one swap table as four channel sources (0 R, 1 G, 2 B, 3 A).
 *
 * @return false for NULL arguments or @p table >= #GX_TEV_SWAP_TABLES.
 */
bool
gx_bp_swap_table(const gx_bp_state *state, unsigned table, uint8_t out[4]);

/**
 * Decode one texture map's image, sampler and TLUT registers.
 *
 * @return false for NULL arguments or @p map >= #GX_TEXMAPS.
 */
bool
gx_bp_texture_map(const gx_bp_state *state, unsigned map, gx_texture_map *out);

/** Decode the parameters of the most recent TLUT load. @return false for NULL. */
bool
gx_bp_tlut_load(const gx_bp_state *state, gx_tlut_load *out);

/**
 * Decode the EFB copy registers (0x49-0x52) into a copy description.
 *
 * The trigger register is decoded even when the program has not written it
 * yet; `to_xfb` and `width`/`height` are the useful fields then.
 *
 * @param state Shadow to read.
 * @param[out] out Receives the copy. `draw_index` is set to 0.
 *
 * @return false for NULL arguments.
 */
bool
gx_bp_efb_copy(const gx_bp_state *state, gx_efb_copy *out);

/**
 * The texture format (GX_TF_*) a copy to a texture writes. The register holds
 * it with its top bit moved to the bottom, so this is not `pixel_format`.
 */
uint8_t
gx_efb_copy_texture_format(const gx_efb_copy *copy);

/** Decode the blend mode. @return false for NULL arguments. */
bool
gx_bp_blend_mode(const gx_bp_state *state, gx_blend_mode *out);

/**
 * The scissor offset: GX subtracts it from the place of every pixel, both of
 * what is drawn and of the scissor box. 0 unless a program moves it.
 *
 * @return false for NULL arguments.
 */
bool
gx_bp_scissor_offset(const gx_bp_state *state, int *x, int *y);

/** Decode the scissor box, moved by its offset and cut to the EFB. @return
 *  false for NULL arguments. */
bool
gx_bp_scissor(const gx_bp_state *state, gx_scissor *out);

/** Decode the line and point sizes. @return false for NULL arguments. */
bool
gx_bp_sizes(const gx_bp_state *state, gx_sizes *out);

/** Decode the depth mode. @return false for NULL arguments. */
bool
gx_bp_z_mode(const gx_bp_state *state, gx_z_mode *out);

/** Decode the alpha test. @return false for NULL arguments. */
bool
gx_bp_alpha_compare(const gx_bp_state *state, gx_alpha_compare *out);
