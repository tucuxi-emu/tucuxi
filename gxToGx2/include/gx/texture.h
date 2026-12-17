/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Decoding of GX texture images from their tiled, big-endian layouts
 *        to linear RGBA8.
 *
 * GX stores every texture as a grid of fixed-size blocks (tiles), row-major,
 * each block 32 bytes (64 for RGBA8) and covering 8x8, 8x4 or 4x4 texels.
 * Images whose size is not a multiple of the block size are padded out to
 * whole blocks in memory. Colour-indexed formats (C4, C8, C14X2) look their
 * colour up in a TLUT (palette) of big-endian 16-bit entries.
 *
 * The decoder reproduces Dolphin's software decoder (`TextureDecoder_Common`
 * and `TextureDecoder_Generic.cpp`), which is checked against hardware:
 *
 * - channel expansion by bit replication (5 bits: `v << 3 | v >> 2`, ...);
 * - I4 and I8 put the intensity in all four channels, alpha included;
 * - IA4 is alpha in the high nibble, IA8 is the alpha byte first;
 * - RGB5A3 with bit 15 set is opaque RGB555, otherwise A3 RGB444;
 * - RGBA8 blocks hold 16 AR pairs followed by 16 GB pairs;
 * - CMPR blocks are four DXT1 sub-blocks (top-left, top-right, bottom-left,
 *   bottom-right) with big-endian colours; the interpolated colours use GX's
 *   3/8 + 5/8 weights instead of DXT1's thirds, and in the three-colour mode
 *   colour 3 is the average colour with zero alpha, not black.
 *
 * Every function here is pure: no allocation, no global state.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Largest texture side GX can address (10-bit width/height minus one). */
#define GX_TEXTURE_MAX_SIDE 1024u

/** Texture formats, as encoded in BP TX_SETIMAGE0 bits 20-23. */
typedef enum gx_texture_format {
   GX_TEXFMT_I4 = 0x0,     /**< 4-bit intensity, 8x8 blocks. */
   GX_TEXFMT_I8 = 0x1,     /**< 8-bit intensity, 8x4 blocks. */
   GX_TEXFMT_IA4 = 0x2,    /**< 4-bit alpha, 4-bit intensity, 8x4 blocks. */
   GX_TEXFMT_IA8 = 0x3,    /**< 8-bit alpha, 8-bit intensity, 4x4 blocks. */
   GX_TEXFMT_RGB565 = 0x4, /**< 4x4 blocks. */
   GX_TEXFMT_RGB5A3 = 0x5, /**< RGB555 or A3RGB444 per texel, 4x4 blocks. */
   GX_TEXFMT_RGBA8 = 0x6,  /**< 4x4 blocks of 64 bytes (AR then GB). */
   GX_TEXFMT_C4 = 0x8,     /**< 4-bit TLUT index, 8x8 blocks. */
   GX_TEXFMT_C8 = 0x9,     /**< 8-bit TLUT index, 8x4 blocks. */
   GX_TEXFMT_C14X2 = 0xA,  /**< 14-bit TLUT index in 16 bits, 4x4 blocks. */
   GX_TEXFMT_CMPR = 0xE    /**< DXT1-like, 8x8 blocks of four 4x4 sub-blocks. */
} gx_texture_format;

/** TLUT entry formats, as encoded in BP TX_SETTLUT bits 10-11. */
typedef enum gx_tlut_format {
   GX_TLUT_IA8 = 0,    /**< Alpha byte, then intensity byte. */
   GX_TLUT_RGB565 = 1,
   GX_TLUT_RGB5A3 = 2
} gx_tlut_format;

/** A palette for the colour-indexed formats. */
typedef struct gx_tlut
{
   const uint8_t *entries; /**< Big-endian 16-bit entries. */
   uint32_t count;         /**< Number of entries available at @c entries. */
   uint8_t format;         /**< #gx_tlut_format. */
} gx_tlut;

/**
 * Describe a format's block (tile).
 *
 * @param format              #gx_texture_format.
 * @param[out] block_width    Texels per block row.
 * @param[out] block_height   Texel rows per block.
 * @param[out] block_bytes    Bytes per block in memory.
 *
 * @return false for an unknown format or NULL outputs.
 */
bool
gx_texture_block(unsigned format, unsigned *block_width, unsigned *block_height,
                 unsigned *block_bytes);

/**
 * Bytes a texture occupies in guest memory, padding included.
 *
 * @param format  #gx_texture_format.
 * @param width   Width in texels, 1 to #GX_TEXTURE_MAX_SIDE.
 * @param height  Height in texels, 1 to #GX_TEXTURE_MAX_SIDE.
 *
 * @return Size in bytes, or 0 for an unknown format or an invalid size.
 */
uint32_t
gx_texture_size(unsigned format, unsigned width, unsigned height);

/**
 * Dimensions of a mip level. Each level halves both sides, never below 1.
 *
 * @param width   Level 0 width in texels.
 * @param height  Level 0 height in texels.
 * @param level   Mip level, 0 to 15.
 * @param[out] level_width  Receives the level's width.
 * @param[out] level_height Receives the level's height.
 *
 * @return false for NULL outputs or out-of-range arguments.
 */
bool
gx_texture_level_size(unsigned width, unsigned height, unsigned level,
                      unsigned *level_width, unsigned *level_height);

/**
 * Bytes one mip level occupies in guest memory, padding included.
 *
 * GX stores each level after the previous one, and every level is padded
 * out to whole blocks (see gx_texture_size()).
 *
 * @param format #gx_texture_format.
 * @param width  Level 0 width in texels.
 * @param height Level 0 height in texels.
 * @param level  Mip level, 0 to 15.
 *
 * @return Size in bytes, or 0 for an invalid argument.
 */
uint32_t
gx_texture_level_bytes(unsigned format, unsigned width, unsigned height, unsigned level);

/**
 * Byte offset of a mip level from the start of the image.
 *
 * @param format #gx_texture_format.
 * @param width  Level 0 width in texels.
 * @param height Level 0 height in texels.
 * @param level  Mip level, 0 to 15.
 *
 * @return Offset in bytes, or 0 for an invalid argument (including level 0).
 */
uint32_t
gx_texture_level_offset(unsigned format, unsigned width, unsigned height, unsigned level);

/**
 * Whether a format reads its colours from a TLUT.
 *
 * @param format #gx_texture_format.
 *
 * @return true for C4, C8 and C14X2.
 */
bool
gx_texture_uses_tlut(unsigned format);

/**
 * Decode one GX texture image to linear RGBA8.
 *
 * Output is `width * height` texels, row-major from the top-left, four bytes
 * each in R, G, B, A order. Indices beyond the TLUT's @c count decode as
 * transparent black, so a short palette never reads out of bounds.
 *
 * @param format       #gx_texture_format.
 * @param width        Width in texels, 1 to #GX_TEXTURE_MAX_SIDE.
 * @param height       Height in texels, 1 to #GX_TEXTURE_MAX_SIDE.
 * @param source       Texture bytes as stored in guest memory.
 * @param source_size  Bytes available; at least gx_texture_size().
 * @param tlut         Palette for colour-indexed formats; ignored otherwise.
 * @param[out] rgba    Destination.
 * @param rgba_size    Bytes available at @p rgba; at least width*height*4.
 *
 * @return false, leaving @p rgba untouched, for an unknown format, an invalid
 *         size, a short buffer, or a colour-indexed format without a TLUT
 *         or with an unknown TLUT format.
 */
bool
gx_texture_decode(unsigned format,
                  unsigned width,
                  unsigned height,
                  const uint8_t *source,
                  size_t source_size,
                  const gx_tlut *tlut,
                  uint8_t *rgba,
                  size_t rgba_size);

/**
 * Decode one mip level of a GX texture image to linear RGBA8.
 *
 * `source` points at the start of the whole image; the level's offset is
 * added internally (gx_texture_level_offset()). Output is the level's
 * `width >> level` by `height >> level` texels, never below 1, row-major
 * RGBA8, as in gx_texture_decode().
 *
 * @param format      #gx_texture_format.
 * @param width       Level 0 width in texels.
 * @param height      Level 0 height in texels.
 * @param level       Mip level, 0 to 15.
 * @param source      Texture bytes as stored in guest memory.
 * @param source_size Bytes available from `source`.
 * @param tlut        Palette for colour-indexed formats; ignored otherwise.
 * @param[out] rgba   Destination.
 * @param rgba_size   Bytes available at @p rgba.
 *
 * @return false, leaving @p rgba untouched, for an invalid argument, a short
 *         buffer, or an invalid palette as in gx_texture_decode().
 */
bool
gx_texture_decode_level(unsigned format,
                        unsigned width,
                        unsigned height,
                        unsigned level,
                        const uint8_t *source,
                        size_t source_size,
                        const gx_tlut *tlut,
                        uint8_t *rgba,
                        size_t rgba_size);

/**
 * Filter one RGBA8 mip level down to the next.
 *
 * Each destination texel is the average of the 1 to 2 texels per axis it
 * covers (a box filter), rounded to nearest. At an odd edge the last column
 * or row is its own neighbour, so it weighs twice. Alpha is averaged like
 * the colour, so it is straight, not premultiplied. The sizes follow
 * gx_texture_mip_chain(): `dest_width` is `(src_width + 1) / 2` and
 * `dest_height` is `(src_height + 1) / 2`.
 *
 * Every function here is pure: no allocation, no global state.
 *
 * @param source       RGBA8 texels, `src_width * src_height` of them.
 * @param src_width    Source width in texels, 1 to #GX_TEXTURE_MAX_SIDE.
 * @param src_height   Source height in texels, 1 to #GX_TEXTURE_MAX_SIDE.
 * @param[out] dest    Destination, `dest_width * dest_height * 4` bytes.
 * @param dest_width   Destination width; `src_width == 1` keeps it at 1.
 * @param dest_height  Destination height; `src_height == 1` keeps it at 1.
 *
 * @return false for NULL arguments or sizes that do not halve the source.
 */
bool
gx_texture_mip_down(const uint8_t *source,
                    unsigned src_width,
                    unsigned src_height,
                    uint8_t *dest,
                    unsigned dest_width,
                    unsigned dest_height);
