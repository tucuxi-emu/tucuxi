/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <string.h>

#include "gx/texture.h"

/* Expected values below are worked out by hand from the GX rules (YAGCD
 * section 17, Dolphin TextureDecoder_Generic.cpp), not from the decoder. */

static uint8_t s_rgba[16 * 16 * 4];

static const uint8_t *
pixel(unsigned width, unsigned x, unsigned y)
{
   return &s_rgba[(y * width + x) * 4u];
}

static bool
is_rgba(const uint8_t *p, unsigned r, unsigned g, unsigned b, unsigned a)
{
   return p[0] == r && p[1] == g && p[2] == b && p[3] == a;
}

static bool
decode(unsigned format, unsigned width, unsigned height, const uint8_t *source, size_t size,
       const gx_tlut *tlut)
{
   memset(s_rgba, 0xCD, sizeof(s_rgba));
   return gx_texture_decode(format, width, height, source, size, tlut, s_rgba, sizeof(s_rgba));
}

GX_TEST(texture_sizes_round_up_to_whole_blocks)
{
   unsigned bw;
   unsigned bh;
   unsigned bytes;

   GX_CHECK(gx_texture_block(GX_TEXFMT_CMPR, &bw, &bh, &bytes));
   GX_CHECK(bw == 8u && bh == 8u && bytes == 32u);
   GX_CHECK(gx_texture_block(GX_TEXFMT_RGBA8, &bw, &bh, &bytes));
   GX_CHECK(bw == 4u && bh == 4u && bytes == 64u);
   GX_CHECK(gx_texture_block(GX_TEXFMT_C8, &bw, &bh, &bytes));
   GX_CHECK(bw == 8u && bh == 4u && bytes == 32u);
   GX_CHECK(!gx_texture_block(0x7, &bw, &bh, &bytes));

   GX_CHECK(gx_texture_size(GX_TEXFMT_I4, 8, 8) == 32u);
   GX_CHECK(gx_texture_size(GX_TEXFMT_I4, 9, 8) == 64u);
   GX_CHECK(gx_texture_size(GX_TEXFMT_I8, 8, 4) == 32u);
   GX_CHECK(gx_texture_size(GX_TEXFMT_RGB565, 5, 5) == 4u * 32u);
   GX_CHECK(gx_texture_size(GX_TEXFMT_RGBA8, 4, 4) == 64u);
   GX_CHECK(gx_texture_size(GX_TEXFMT_CMPR, 16, 16) == 128u);
   GX_CHECK(gx_texture_size(GX_TEXFMT_C14X2, 1024, 1024) == 2u * 1024u * 1024u);
   GX_CHECK(gx_texture_size(GX_TEXFMT_I8, 0, 4) == 0u);
   GX_CHECK(gx_texture_size(GX_TEXFMT_I8, 1025, 4) == 0u);
   GX_CHECK(gx_texture_size(0xF, 8, 8) == 0u);
   GX_CHECK(gx_texture_uses_tlut(GX_TEXFMT_C4) && !gx_texture_uses_tlut(GX_TEXFMT_I4));
}

GX_TEST(texture_i4_high_nibble_first_into_all_channels)
{
   uint8_t block[32] = {0};
   block[0] = 0x1F; /* texels (0,0) = 1, (1,0) = 15 */
   block[4] = 0xA0; /* texel (0,1) = 10 */
   GX_CHECK(decode(GX_TEXFMT_I4, 8, 8, block, sizeof(block), NULL));
   GX_CHECK(is_rgba(pixel(8, 0, 0), 0x11, 0x11, 0x11, 0x11));
   GX_CHECK(is_rgba(pixel(8, 1, 0), 0xFF, 0xFF, 0xFF, 0xFF));
   GX_CHECK(is_rgba(pixel(8, 0, 1), 0xAA, 0xAA, 0xAA, 0xAA));
   GX_CHECK(is_rgba(pixel(8, 7, 7), 0, 0, 0, 0));
}

GX_TEST(texture_i8_blocks_are_row_major_tiles)
{
   /* 16x4: two 8x4 blocks side by side. */
   uint8_t source[64] = {0};
   source[0] = 0x10;           /* (0,0) */
   source[8 * 3 + 7] = 0x20;   /* (7,3) */
   source[32] = 0x42;          /* second block: (8,0) */
   source[32 + 8 + 1] = 0x99;  /* (9,1) */
   GX_CHECK(decode(GX_TEXFMT_I8, 16, 4, source, sizeof(source), NULL));
   GX_CHECK(is_rgba(pixel(16, 0, 0), 0x10, 0x10, 0x10, 0x10));
   GX_CHECK(is_rgba(pixel(16, 7, 3), 0x20, 0x20, 0x20, 0x20));
   GX_CHECK(is_rgba(pixel(16, 8, 0), 0x42, 0x42, 0x42, 0x42));
   GX_CHECK(is_rgba(pixel(16, 9, 1), 0x99, 0x99, 0x99, 0x99));
}

GX_TEST(texture_ia4_and_ia8_put_alpha_first)
{
   uint8_t ia4[32] = {0};
   ia4[0] = 0x3C; /* alpha 3, intensity 12 */
   GX_CHECK(decode(GX_TEXFMT_IA4, 8, 4, ia4, sizeof(ia4), NULL));
   GX_CHECK(is_rgba(pixel(8, 0, 0), 0xCC, 0xCC, 0xCC, 0x33));

   uint8_t ia8[32] = {0};
   ia8[2] = 0x80; /* texel (1,0): alpha */
   ia8[3] = 0x40; /*               intensity */
   GX_CHECK(decode(GX_TEXFMT_IA8, 4, 4, ia8, sizeof(ia8), NULL));
   GX_CHECK(is_rgba(pixel(4, 1, 0), 0x40, 0x40, 0x40, 0x80));
}

GX_TEST(texture_rgb565_expands_by_bit_replication)
{
   uint8_t block[32] = {0};
   const uint8_t texels[] = {0xF8, 0x00, 0x07, 0xE0, 0x00, 0x1F, 0x84, 0x10};
   memcpy(block, texels, sizeof(texels));
   GX_CHECK(decode(GX_TEXFMT_RGB565, 4, 4, block, sizeof(block), NULL));
   GX_CHECK(is_rgba(pixel(4, 0, 0), 255, 0, 0, 255));
   GX_CHECK(is_rgba(pixel(4, 1, 0), 0, 255, 0, 255));
   GX_CHECK(is_rgba(pixel(4, 2, 0), 0, 0, 255, 255));
   /* 0x8410: r = 16 -> 132, g = 32 -> 130, b = 16 -> 132. */
   GX_CHECK(is_rgba(pixel(4, 3, 0), 132, 130, 132, 255));
}

GX_TEST(texture_rgb5a3_switches_on_bit_15)
{
   uint8_t block[32] = {0};
   const uint8_t texels[] = {0xFC, 0x00, 0x3F, 0x00, 0x71, 0x23};
   memcpy(block, texels, sizeof(texels));
   GX_CHECK(decode(GX_TEXFMT_RGB5A3, 4, 4, block, sizeof(block), NULL));
   GX_CHECK(is_rgba(pixel(4, 0, 0), 255, 0, 0, 255));
   /* A3 = 3 expands to 0b011011 01 = 0x6D. */
   GX_CHECK(is_rgba(pixel(4, 1, 0), 255, 0, 0, 0x6D));
   GX_CHECK(is_rgba(pixel(4, 2, 0), 0x11, 0x22, 0x33, 0xFF));
}

GX_TEST(texture_rgba8_splits_ar_and_gb_halves)
{
   uint8_t block[64] = {0};
   block[2] = 0x7F;  /* texel (1,0) alpha */
   block[3] = 0x10;  /*             red */
   block[34] = 0x20; /*             green */
   block[35] = 0x30; /*             blue */
   block[30] = 0xEE; /* texel (3,3) alpha */
   block[63] = 0x05; /*             blue */
   GX_CHECK(decode(GX_TEXFMT_RGBA8, 4, 4, block, sizeof(block), NULL));
   GX_CHECK(is_rgba(pixel(4, 1, 0), 0x10, 0x20, 0x30, 0x7F));
   GX_CHECK(is_rgba(pixel(4, 3, 3), 0, 0, 0x05, 0xEE));
}

/* One 8x8 CMPR block: four big-endian DXT1 sub-blocks in Z order. */
static void
cmpr_block(uint8_t block[32])
{
   static const uint8_t sub[4][8] = {
      /* Top-left: red > blue, four-colour mode; row 0 selects 0, 1, 2, 3. */
      {0xF8, 0x00, 0x00, 0x1F, 0x1B, 0x00, 0x00, 0x00},
      /* Top-right: blue < red, three-colour mode; row 0 selects 2, 3, 0, 0. */
      {0x00, 0x1F, 0xF8, 0x00, 0xB0, 0x00, 0x00, 0x00},
      /* Bottom-left: white, all selector 0. */
      {0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00},
      /* Bottom-right: black < green; row 0 selects 1 first. */
      {0x00, 0x00, 0x07, 0xE0, 0x40, 0x00, 0x00, 0x00},
   };
   memcpy(block, sub, 32);
}

GX_TEST(texture_cmpr_uses_gx_blend_weights_and_transparent_average)
{
   uint8_t block[32];
   cmpr_block(block);
   GX_CHECK(decode(GX_TEXFMT_CMPR, 8, 8, block, sizeof(block), NULL));
   GX_CHECK(is_rgba(pixel(8, 0, 0), 255, 0, 0, 255));
   GX_CHECK(is_rgba(pixel(8, 1, 0), 0, 0, 255, 255));
   /* Colour 2 = (3 * c1 + 5 * c0) / 8: r = 1275 >> 3 = 159, b = 765 >> 3 = 95. */
   GX_CHECK(is_rgba(pixel(8, 2, 0), 159, 0, 95, 255));
   GX_CHECK(is_rgba(pixel(8, 3, 0), 95, 0, 159, 255));
   /* Three-colour mode: 2 is the average, 3 the same average with alpha 0. */
   GX_CHECK(is_rgba(pixel(8, 4, 0), 127, 0, 127, 255));
   GX_CHECK(is_rgba(pixel(8, 5, 0), 127, 0, 127, 0));
   GX_CHECK(is_rgba(pixel(8, 6, 0), 0, 0, 255, 255));
   GX_CHECK(is_rgba(pixel(8, 3, 7), 255, 255, 255, 255));
   GX_CHECK(is_rgba(pixel(8, 4, 4), 0, 255, 0, 255));
   GX_CHECK(is_rgba(pixel(8, 5, 4), 0, 0, 0, 255));
}

/* The texels of whole blocks go through a loop per format; those of blocks
 * that reach past the edge go one by one. Both must agree: decode an image,
 * and the same one a texel smaller each way. */
GX_TEST(texture_whole_and_cut_blocks_decode_alike)
{
   static const uint8_t formats[] = {
      GX_TEXFMT_I4, GX_TEXFMT_I8, GX_TEXFMT_IA4, GX_TEXFMT_IA8, GX_TEXFMT_RGB565,
      GX_TEXFMT_RGB5A3, GX_TEXFMT_RGBA8, GX_TEXFMT_C4, GX_TEXFMT_C8, GX_TEXFMT_C14X2,
      GX_TEXFMT_CMPR,
   };
   static uint8_t source[16 * 16 * 4];
   static uint8_t whole[16 * 16 * 4];
   static uint8_t cut[15 * 15 * 4];
   uint8_t entries[512];
   uint32_t random = 1;
   for (unsigned i = 0; i < sizeof(source); i++) {
      random = random * 1103515245u + 12345u;
      source[i] = (uint8_t) (random >> 16);
      entries[i % sizeof(entries)] = (uint8_t) (random >> 24);
   }
   for (unsigned f = 0; f < sizeof(formats); f++) {
      for (unsigned palette = 0; palette < 3; palette++) {
         const gx_tlut tlut = { entries, sizeof(entries) / 2u, (uint8_t) palette };
         GX_CHECK(gx_texture_decode(formats[f], 16, 16, source, sizeof(source), &tlut, whole,
                                    sizeof(whole)));
         GX_CHECK(gx_texture_decode(formats[f], 15, 15, source, sizeof(source), &tlut, cut,
                                    sizeof(cut)));
         for (unsigned y = 0; y < 15; y++) {
            GX_CHECK(memcmp(whole + y * 64u, cut + y * 60u, 60) == 0);
         }
      }
   }
}

GX_TEST(texture_partial_blocks_skip_padding)
{
   uint8_t block[32];
   cmpr_block(block);
   GX_CHECK(decode(GX_TEXFMT_CMPR, 6, 5, block, sizeof(block), NULL));
   GX_CHECK(is_rgba(pixel(6, 5, 0), 127, 0, 127, 0));
   GX_CHECK(is_rgba(pixel(6, 4, 4), 0, 255, 0, 255));
   /* Nothing is written past width * height texels. */
   GX_CHECK(s_rgba[6 * 5 * 4] == 0xCD);
}

GX_TEST(texture_color_indexed_formats_look_up_the_tlut)
{
   /* RGB565 palette: red, green, blue. */
   const uint8_t palette[] = {0xF8, 0x00, 0x07, 0xE0, 0x00, 0x1F};
   gx_tlut tlut = {palette, 3, GX_TLUT_RGB565};

   uint8_t c4[32] = {0};
   c4[0] = 0x21; /* (0,0) index 2, (1,0) index 1 */
   c4[1] = 0xF0; /* (2,0) index 15: past the palette */
   GX_CHECK(decode(GX_TEXFMT_C4, 8, 8, c4, sizeof(c4), &tlut));
   GX_CHECK(is_rgba(pixel(8, 0, 0), 0, 0, 255, 255));
   GX_CHECK(is_rgba(pixel(8, 1, 0), 0, 255, 0, 255));
   GX_CHECK(is_rgba(pixel(8, 2, 0), 0, 0, 0, 0));
   GX_CHECK(is_rgba(pixel(8, 3, 0), 255, 0, 0, 255));

   uint8_t c8[32] = {0};
   c8[9] = 1; /* (1,1) */
   GX_CHECK(decode(GX_TEXFMT_C8, 8, 4, c8, sizeof(c8), &tlut));
   GX_CHECK(is_rgba(pixel(8, 1, 1), 0, 255, 0, 255));

   uint8_t c14[32] = {0};
   c14[0] = 0xC0; /* the top two bits are not part of the index */
   c14[1] = 0x02;
   GX_CHECK(decode(GX_TEXFMT_C14X2, 4, 4, c14, sizeof(c14), &tlut));
   GX_CHECK(is_rgba(pixel(4, 0, 0), 0, 0, 255, 255));

   /* IA8 and RGB5A3 palettes decode like the matching texel formats. */
   const uint8_t ia8[] = {0x80, 0x40};
   gx_tlut ia8_tlut = {ia8, 1, GX_TLUT_IA8};
   GX_CHECK(decode(GX_TEXFMT_C8, 8, 4, c8, sizeof(c8), &ia8_tlut));
   GX_CHECK(is_rgba(pixel(8, 0, 0), 0x40, 0x40, 0x40, 0x80));
   const uint8_t rgb5a3[] = {0x71, 0x23};
   gx_tlut rgb5a3_tlut = {rgb5a3, 1, GX_TLUT_RGB5A3};
   GX_CHECK(decode(GX_TEXFMT_C8, 8, 4, c8, sizeof(c8), &rgb5a3_tlut));
   GX_CHECK(is_rgba(pixel(8, 0, 0), 0x11, 0x22, 0x33, 0xFF));
}

GX_TEST(texture_mip_level_offsets_and_decode)
{
   unsigned width;
   unsigned height;

   /* Each level is the level above halved, never below 1. */
   GX_CHECK(gx_texture_level_size(16, 8, 0, &width, &height) && width == 16 && height == 8);
   GX_CHECK(gx_texture_level_size(16, 8, 1, &width, &height) && width == 8 && height == 4);
   GX_CHECK(gx_texture_level_size(16, 8, 4, &width, &height) && width == 1 && height == 1);
   GX_CHECK(!gx_texture_level_size(16, 8, 16, &width, &height));

   /* RGBA8 16x16: 1024 + 256 + 64 + 64 + 64 bytes, whole 4x4 blocks. */
   GX_CHECK(gx_texture_level_bytes(GX_TEXFMT_RGBA8, 16, 16, 0) == 1024u);
   GX_CHECK(gx_texture_level_bytes(GX_TEXFMT_RGBA8, 16, 16, 1) == 256u);
   GX_CHECK(gx_texture_level_bytes(GX_TEXFMT_RGBA8, 16, 16, 2) == 64u);
   GX_CHECK(gx_texture_level_bytes(GX_TEXFMT_RGBA8, 16, 16, 3) == 64u);
   GX_CHECK(gx_texture_level_bytes(GX_TEXFMT_RGBA8, 16, 16, 4) == 64u);
   GX_CHECK(gx_texture_level_offset(GX_TEXFMT_RGBA8, 16, 16, 0) == 0u);
   GX_CHECK(gx_texture_level_offset(GX_TEXFMT_RGBA8, 16, 16, 1) == 1024u);
   GX_CHECK(gx_texture_level_offset(GX_TEXFMT_RGBA8, 16, 16, 2) == 1280u);
   GX_CHECK(gx_texture_level_offset(GX_TEXFMT_RGBA8, 16, 16, 3) == 1344u);
   GX_CHECK(gx_texture_level_offset(GX_TEXFMT_RGBA8, 16, 16, 4) == 1408u);

   /* Level 1's first block starts at 1024: make its (0,0) texel red. */
   uint8_t source[1472] = {0};
   source[1024 + 0] = 0xFF;
   source[1024 + 1] = 0xFF;
   memset(s_rgba, 0xCD, sizeof(s_rgba));
   GX_CHECK(gx_texture_decode_level(GX_TEXFMT_RGBA8, 16, 16, 1, source, sizeof(source),
                                    NULL, s_rgba, sizeof(s_rgba)));
   GX_CHECK(is_rgba(pixel(8, 0, 0), 0xFF, 0, 0, 0xFF));
   /* A short image cannot decode a later level. */
   GX_CHECK(!gx_texture_decode_level(GX_TEXFMT_RGBA8, 16, 16, 1, source, 1024, NULL,
                                     s_rgba, sizeof(s_rgba)));
}

GX_TEST(texture_decode_rejects_bad_arguments_without_writing)
{
   uint8_t source[64] = {0};
   gx_tlut bad_format = {source, 1, 3};

   GX_CHECK(!decode(GX_TEXFMT_I8, 8, 4, source, 31, NULL));
   GX_CHECK(!decode(0x7, 8, 4, source, sizeof(source), NULL));
   GX_CHECK(!decode(GX_TEXFMT_I8, 0, 4, source, sizeof(source), NULL));
   GX_CHECK(!decode(GX_TEXFMT_C8, 8, 4, source, sizeof(source), NULL));
   GX_CHECK(!decode(GX_TEXFMT_C8, 8, 4, source, sizeof(source), &bad_format));
   GX_CHECK(!gx_texture_decode(GX_TEXFMT_I8, 8, 4, source, sizeof(source), NULL, s_rgba,
                               8 * 4 * 4 - 1));
   GX_CHECK(!gx_texture_decode(GX_TEXFMT_I8, 8, 4, NULL, sizeof(source), NULL, s_rgba,
                               sizeof(s_rgba)));
   GX_CHECK(s_rgba[0] == 0xCD);
}
