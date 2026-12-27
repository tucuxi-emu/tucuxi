/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief GX texture formats to linear RGBA8.
 *
 * Sources: Dolphin `Source/Core/VideoCommon/TextureDecoder_Common.cpp` and
 * `TextureDecoder_Generic.cpp` (texel rules, CMPR blending), and YAGCD
 * section 17 (block sizes and layouts). See gx/texture.h for the rules.
 *
 * The decoder walks the image block by block and fetches each texel through
 * one function, block_texel(), which keeps every rule in one small, testable
 * place. For whole blocks the compiler makes a loop per format out of it
 * (decode_whole_block()).
 */

#include "gx/texture.h"

#include <string.h>

typedef struct texel
{
   uint8_t c[4]; /* R, G, B, A */
} texel;

static texel
make_texel(unsigned r, unsigned g, unsigned b, unsigned a)
{
   texel t;
   t.c[0] = (uint8_t) r;
   t.c[1] = (uint8_t) g;
   t.c[2] = (uint8_t) b;
   t.c[3] = (uint8_t) a;
   return t;
}

/* Channel expansion by bit replication, as GX's texture unit does it. */
static unsigned
expand3(unsigned v)
{
   return (v << 5) | (v << 2) | (v >> 1);
}

static unsigned
expand4(unsigned v)
{
   return (v << 4) | v;
}

static unsigned
expand5(unsigned v)
{
   return (v << 3) | (v >> 2);
}

static unsigned
expand6(unsigned v)
{
   return (v << 2) | (v >> 4);
}

static unsigned
read_be16(const uint8_t *p)
{
   return (unsigned) p[0] << 8 | p[1];
}

static texel
decode_ia8(unsigned value)
{
   const unsigned i = value & 0xFFu;
   return make_texel(i, i, i, value >> 8);
}

static texel
decode_rgb565(unsigned value)
{
   return make_texel(expand5((value >> 11) & 0x1Fu), expand6((value >> 5) & 0x3Fu),
                     expand5(value & 0x1Fu), 0xFFu);
}

static texel
decode_rgb5a3(unsigned value)
{
   if (value & 0x8000u) {
      return make_texel(expand5((value >> 10) & 0x1Fu), expand5((value >> 5) & 0x1Fu),
                        expand5(value & 0x1Fu), 0xFFu);
   }
   return make_texel(expand4((value >> 8) & 0xFu), expand4((value >> 4) & 0xFu),
                     expand4(value & 0xFu), expand3((value >> 12) & 0x7u));
}

static texel
lookup_tlut(const gx_tlut *tlut, unsigned index)
{
   if (index >= tlut->count) {
      return make_texel(0, 0, 0, 0);
   }
   const unsigned value = read_be16(tlut->entries + index * 2u);
   switch (tlut->format) {
   case GX_TLUT_IA8:
      return decode_ia8(value);
   case GX_TLUT_RGB565:
      return decode_rgb565(value);
   default:
      return decode_rgb5a3(value);
   }
}

/* 4-bit value of texel (x, y) in an 8x8 block of nibbles, high nibble first. */
static unsigned
nibble(const uint8_t *block, unsigned x, unsigned y)
{
   const uint8_t byte = block[(y * 8u + x) / 2u];
   return (x & 1u) ? (byte & 0xFu) : (byte >> 4);
}

/* One texel of a CMPR block: four 8-byte DXT1 sub-blocks in Z order. */
static texel
cmpr_texel(const uint8_t *block, unsigned x, unsigned y)
{
   const uint8_t *sub = block + ((y / 4u) * 2u + (x / 4u)) * 8u;
   const unsigned c0 = read_be16(sub);
   const unsigned c1 = read_be16(sub + 2);
   const unsigned selector = (sub[4u + (y % 4u)] >> (6u - 2u * (x % 4u))) & 3u;
   const texel e0 = decode_rgb565(c0);
   const texel e1 = decode_rgb565(c1);

   switch (selector) {
   case 0:
      return e0;
   case 1:
      return e1;
   default:
      break;
   }

   texel out;
   if (c0 > c1) {
      /* GX blends 5/8 + 3/8, nearer the selected end, not DXT1's thirds. */
      const texel *near = (selector == 2) ? &e0 : &e1;
      const texel *far = (selector == 2) ? &e1 : &e0;
      for (unsigned i = 0; i < 3; i++) {
         out.c[i] = (uint8_t) ((far->c[i] * 3u + near->c[i] * 5u) >> 3);
      }
      out.c[3] = 0xFFu;
      return out;
   }
   for (unsigned i = 0; i < 3; i++) {
      out.c[i] = (uint8_t) ((e0.c[i] + e1.c[i]) / 2u);
   }
   /* Three-colour mode: colour 3 keeps the average but is transparent. */
   out.c[3] = (selector == 2) ? 0xFFu : 0u;
   return out;
}

/* Texel (x, y) of one block; the format and TLUT were validated already. */
static inline __attribute__((always_inline)) texel
block_texel(unsigned format, const uint8_t *block, unsigned x, unsigned y, const gx_tlut *tlut)
{
   switch (format) {
   case GX_TEXFMT_I4: {
      const unsigned i = expand4(nibble(block, x, y));
      return make_texel(i, i, i, i);
   }
   case GX_TEXFMT_I8: {
      const unsigned i = block[y * 8u + x];
      return make_texel(i, i, i, i);
   }
   case GX_TEXFMT_IA4: {
      const unsigned value = block[y * 8u + x];
      const unsigned i = expand4(value & 0xFu);
      return make_texel(i, i, i, expand4(value >> 4));
   }
   case GX_TEXFMT_IA8:
      return decode_ia8(read_be16(block + (y * 4u + x) * 2u));
   case GX_TEXFMT_RGB565:
      return decode_rgb565(read_be16(block + (y * 4u + x) * 2u));
   case GX_TEXFMT_RGB5A3:
      return decode_rgb5a3(read_be16(block + (y * 4u + x) * 2u));
   case GX_TEXFMT_RGBA8: {
      const uint8_t *ar = block + (y * 4u + x) * 2u;
      const uint8_t *gb = ar + 32u;
      return make_texel(ar[1], gb[0], gb[1], ar[0]);
   }
   case GX_TEXFMT_C4:
      return lookup_tlut(tlut, nibble(block, x, y));
   case GX_TEXFMT_C8:
      return lookup_tlut(tlut, block[y * 8u + x]);
   case GX_TEXFMT_C14X2:
      return lookup_tlut(tlut, read_be16(block + (y * 4u + x) * 2u) & 0x3FFFu);
   default:
      return cmpr_texel(block, x, y);
   }
}

static inline __attribute__((always_inline)) void
decode_block_as(unsigned format, unsigned width, unsigned height, const uint8_t *block,
                const gx_tlut *tlut, uint8_t *out, size_t pitch)
{
   for (unsigned y = 0; y < height; y++, out += pitch) {
      for (unsigned x = 0; x < width; x++) {
         const texel t = block_texel(format, block, x, y, tlut);
         memcpy(out + x * 4u, t.c, 4);
      }
   }
}

/* A block with no texel past the image's edge. Naming the format and size in
 * each call lets the compiler leave out the choice of format per texel. */
static void
decode_whole_block(unsigned format, const uint8_t *block, const gx_tlut *tlut, uint8_t *out,
                   size_t pitch)
{
   switch (format) {
   case GX_TEXFMT_I4:
      decode_block_as(GX_TEXFMT_I4, 8, 8, block, tlut, out, pitch);
      break;
   case GX_TEXFMT_I8:
      decode_block_as(GX_TEXFMT_I8, 8, 4, block, tlut, out, pitch);
      break;
   case GX_TEXFMT_IA4:
      decode_block_as(GX_TEXFMT_IA4, 8, 4, block, tlut, out, pitch);
      break;
   case GX_TEXFMT_IA8:
      decode_block_as(GX_TEXFMT_IA8, 4, 4, block, tlut, out, pitch);
      break;
   case GX_TEXFMT_RGB565:
      decode_block_as(GX_TEXFMT_RGB565, 4, 4, block, tlut, out, pitch);
      break;
   case GX_TEXFMT_RGB5A3:
      decode_block_as(GX_TEXFMT_RGB5A3, 4, 4, block, tlut, out, pitch);
      break;
   case GX_TEXFMT_RGBA8:
      decode_block_as(GX_TEXFMT_RGBA8, 4, 4, block, tlut, out, pitch);
      break;
   case GX_TEXFMT_C4:
      decode_block_as(GX_TEXFMT_C4, 8, 8, block, tlut, out, pitch);
      break;
   case GX_TEXFMT_C8:
      decode_block_as(GX_TEXFMT_C8, 8, 4, block, tlut, out, pitch);
      break;
   case GX_TEXFMT_C14X2:
      decode_block_as(GX_TEXFMT_C14X2, 4, 4, block, tlut, out, pitch);
      break;
   default:
      decode_block_as(GX_TEXFMT_CMPR, 8, 8, block, tlut, out, pitch);
      break;
   }
}

bool
gx_texture_block(unsigned format, unsigned *block_width, unsigned *block_height,
                 unsigned *block_bytes)
{
   if (!block_width || !block_height || !block_bytes) {
      return false;
   }
   *block_bytes = 32u;
   switch (format) {
   case GX_TEXFMT_I4:
   case GX_TEXFMT_C4:
   case GX_TEXFMT_CMPR:
      *block_width = 8u;
      *block_height = 8u;
      return true;
   case GX_TEXFMT_I8:
   case GX_TEXFMT_IA4:
   case GX_TEXFMT_C8:
      *block_width = 8u;
      *block_height = 4u;
      return true;
   case GX_TEXFMT_RGBA8:
      *block_bytes = 64u;
      /* fall through */
   case GX_TEXFMT_IA8:
   case GX_TEXFMT_RGB565:
   case GX_TEXFMT_RGB5A3:
   case GX_TEXFMT_C14X2:
      *block_width = 4u;
      *block_height = 4u;
      return true;
   default:
      return false;
   }
}

uint32_t
gx_texture_size(unsigned format, unsigned width, unsigned height)
{
   unsigned block_width;
   unsigned block_height;
   unsigned block_bytes;

   if (width == 0 || height == 0 || width > GX_TEXTURE_MAX_SIDE ||
       height > GX_TEXTURE_MAX_SIDE ||
       !gx_texture_block(format, &block_width, &block_height, &block_bytes)) {
      return 0;
   }
   const uint32_t blocks_x = (width + block_width - 1u) / block_width;
   const uint32_t blocks_y = (height + block_height - 1u) / block_height;
   return blocks_x * blocks_y * block_bytes;
}

bool
gx_texture_uses_tlut(unsigned format)
{
   return format == GX_TEXFMT_C4 || format == GX_TEXFMT_C8 || format == GX_TEXFMT_C14X2;
}

bool
gx_texture_level_size(unsigned width, unsigned height, unsigned level,
                      unsigned *level_width, unsigned *level_height)
{
   if (!level_width || !level_height || width == 0 || height == 0 ||
       width > GX_TEXTURE_MAX_SIDE || height > GX_TEXTURE_MAX_SIDE || level > 15u) {
      return false;
   }
   *level_width = width >> level;
   *level_height = height >> level;
   if (*level_width == 0) {
      *level_width = 1;
   }
   if (*level_height == 0) {
      *level_height = 1;
   }
   return true;
}

uint32_t
gx_texture_level_bytes(unsigned format, unsigned width, unsigned height, unsigned level)
{
   unsigned level_width;
   unsigned level_height;
   if (!gx_texture_level_size(width, height, level, &level_width, &level_height)) {
      return 0;
   }
   return gx_texture_size(format, level_width, level_height);
}

uint32_t
gx_texture_level_offset(unsigned format, unsigned width, unsigned height, unsigned level)
{
   if (level > 15u) {
      return 0;
   }
   uint32_t offset = 0;
   for (unsigned i = 0; i < level; i++) {
      const uint32_t bytes = gx_texture_level_bytes(format, width, height, i);
      if (bytes == 0 || offset > UINT32_MAX - bytes) {
         return 0;
      }
      offset += bytes;
   }
   return offset;
}

bool
gx_texture_decode(unsigned format,
                  unsigned width,
                  unsigned height,
                  const uint8_t *source,
                  size_t source_size,
                  const gx_tlut *tlut,
                  uint8_t *rgba,
                  size_t rgba_size)
{
   return gx_texture_decode_level(format, width, height, 0, source, source_size, tlut, rgba,
                                  rgba_size);
}

bool
gx_texture_decode_level(unsigned format,
                        unsigned width,
                        unsigned height,
                        unsigned level,
                        const uint8_t *source,
                        size_t source_size,
                        const gx_tlut *tlut,
                        uint8_t *rgba,
                        size_t rgba_size)
{
   unsigned block_width;
   unsigned block_height;
   unsigned block_bytes;
   unsigned level_width;
   unsigned level_height;
   if (!gx_texture_level_size(width, height, level, &level_width, &level_height)) {
      return false;
   }
   const uint32_t offset = gx_texture_level_offset(format, width, height, level);
   const uint32_t size = gx_texture_size(format, level_width, level_height);

   if (size == 0 || !source || !rgba || source_size < (size_t) offset + size ||
       rgba_size < (size_t) level_width * level_height * 4u ||
       !gx_texture_block(format, &block_width, &block_height, &block_bytes)) {
      return false;
   }
   if (gx_texture_uses_tlut(format) &&
       (!tlut || (!tlut->entries && tlut->count != 0) || tlut->format > GX_TLUT_RGB5A3)) {
      return false;
   }

   source += offset;
   const unsigned blocks_x = (level_width + block_width - 1u) / block_width;
   const unsigned blocks_y = (level_height + block_height - 1u) / block_height;
   for (unsigned by = 0; by < blocks_y; by++) {
      for (unsigned bx = 0; bx < blocks_x; bx++) {
         const uint8_t *block = source + ((size_t) by * blocks_x + bx) * block_bytes;
         if ((by + 1u) * block_height <= level_height &&
             (bx + 1u) * block_width <= level_width) {
            decode_whole_block(format, block, tlut,
                               rgba + ((size_t) by * block_height * level_width +
                                       (size_t) bx * block_width) * 4u,
                               (size_t) level_width * 4u);
            continue;
         }
         for (unsigned y = 0; y < block_height; y++) {
            const unsigned row = by * block_height + y;
            for (unsigned x = 0; x < block_width; x++) {
               const unsigned column = bx * block_width + x;
               /* Padding texels past the image edge are skipped. */
               if (row >= level_height || column >= level_width) {
                  continue;
               }
               const texel t = block_texel(format, block, x, y, tlut);
               memcpy(rgba + ((size_t) row * level_width + column) * 4u, t.c, 4);
            }
         }
      }
   }
   return true;
}

bool
gx_texture_mip_down(const uint8_t *source,
                    unsigned src_width,
                    unsigned src_height,
                    uint8_t *dest,
                    unsigned dest_width,
                    unsigned dest_height)
{
   if (!source || !dest || src_width == 0 || src_height == 0 ||
       src_width > GX_TEXTURE_MAX_SIDE || src_height > GX_TEXTURE_MAX_SIDE || dest_width == 0 ||
       dest_height == 0 || dest_width != (src_width + 1u) / 2u ||
       dest_height != (src_height + 1u) / 2u) {
      return false;
   }
   for (unsigned y = 0; y < dest_height; y++) {
      const unsigned y0 = y * 2u;
      const unsigned y1 = y0 + 1u < src_height ? y0 + 1u : y0;
      for (unsigned x = 0; x < dest_width; x++) {
         const unsigned x0 = x * 2u;
         const unsigned x1 = x0 + 1u < src_width ? x0 + 1u : x0;
         const uint8_t *t00 = source + ((size_t) y0 * src_width + x0) * 4u;
         const uint8_t *t01 = source + ((size_t) y0 * src_width + x1) * 4u;
         const uint8_t *t10 = source + ((size_t) y1 * src_width + x0) * 4u;
         const uint8_t *t11 = source + ((size_t) y1 * src_width + x1) * 4u;
         uint8_t *out = dest + ((size_t) y * dest_width + x) * 4u;
         for (unsigned c = 0; c < 4u; c++) {
            const unsigned sum = (unsigned) t00[c] + t01[c] + t10[c] + t11[c];
            /* Divide by the 2x2 box (rounded up at the edge, so the
             * repeated texel counts twice) and round to nearest. */
            out[c] = (uint8_t) ((sum + 2u) / 4u);
         }
      }
   }
   return true;
}
