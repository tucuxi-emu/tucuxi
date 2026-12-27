/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What a converting EFB copy makes of a pixel, and its shader. */
#include "test.h"

#include <math.h>
#include <string.h>

#include "gx/copy_glsl.h"
#include "gx/efb_textures.h"

static gx_efb_copy
copy_of(unsigned format, unsigned efb_format)
{
   gx_efb_copy copy;
   memset(&copy, 0, sizeof(copy));
   copy.width = 64;
   copy.height = 32;
   copy.pixel_format = (uint8_t) (((format & 7u) << 1) | (format >> 3));
   copy.efb_format = (uint8_t) efb_format;
   copy.auto_conv = true;
   return copy;
}

/* The shader's sums, on the bytes of one pixel. */
static uint32_t
convert(const gx_efb_copy *copy, uint32_t rgba)
{
   gx_copy_uniforms u;
   gx_copy_uniforms_from_copy(copy, &u);
   uint32_t out = 0;
   for (unsigned c = 0; c < 4u; c++) {
      float value = u.offset[c];
      for (unsigned i = 0; i < 4u; i++) {
         value += u.rows[c][i] * (float) ((rgba >> (24u - i * 8u)) & 0xFFu);
      }
      value = floorf(value + 0.5f);
      value = value < 0.0f ? 0.0f : value > 255.0f ? 255.0f : value;
      const float result = floorf(value / u.drop[c]) / u.top[c];
      out = (out << 8) | (uint32_t) (result * 255.0f + 0.5f);
   }
   return out;
}

GX_TEST(copy_picks_the_channels_of_its_format)
{
   const uint32_t pixel = 0x12345678u;
   static const struct { unsigned format; uint32_t expect; } cases[] = {
      { 0x0, 0x11111111u }, { 0x2, 0x11111177u }, { 0x3, 0x12121278u }, { 0x4, 0x12345678u },
      { 0x5, 0x12345678u }, { 0x6, 0x12345678u }, { 0x7, 0x78787878u }, { 0x8, 0x12121212u },
      { 0x9, 0x34343434u }, { 0xA, 0x56565656u }, { 0xB, 0x12121234u }, { 0xC, 0x34343456u },
   };
   for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      const gx_efb_copy copy = copy_of(cases[i].format, GX_EFB_RGBA6);
      GX_CHECK(convert(&copy, pixel) == cases[i].expect);
   }
   /* An EFB without alpha gives 255, also to a copy of only the alpha. */
   gx_efb_copy copy = copy_of(0x7, 0);
   GX_CHECK(convert(&copy, pixel) == 0xFFFFFFFFu);
   copy = copy_of(0x3, 0);
   GX_CHECK(convert(&copy, pixel) == 0x121212FFu);
}

GX_TEST(copy_makes_greyscale_from_all_three_colours)
{
   gx_efb_copy copy = copy_of(0x1, GX_EFB_RGBA6); /* I8 */
   copy.intensity_fmt = true;
   GX_CHECK(convert(&copy, 0x00000000u) == 0x10101010u); /* black is 16 */
   GX_CHECK(convert(&copy, 0xFFFFFF00u) == 0xEBEBEBEBu); /* white is 235 */
   GX_CHECK(convert(&copy, 0xFF000000u) == 0x52525252u); /* 66*255/256 + 16 = 81.7 */
   GX_CHECK(convert(&copy, 0x00FF0000u) == 0x90909090u); /* 129*255/256 + 16 = 144.5 */
   copy = copy_of(0x3, GX_EFB_RGBA6); /* IA8 */
   copy.intensity_fmt = true;
   GX_CHECK(convert(&copy, 0xFFFFFF40u) == 0xEBEBEB40u);
   copy = copy_of(0x6, GX_EFB_RGBA6); /* YUVA8 */
   copy.intensity_fmt = true;
   GX_CHECK(convert(&copy, 0x80808020u) == 0x7E808020u);
   /* The bit alone does nothing without automatic conversion. */
   copy.auto_conv = false;
   GX_CHECK(convert(&copy, 0x80402020u) == 0x80402020u);
}

GX_TEST(copy_takes_the_bytes_of_the_depth)
{
   /* The shader splits the depth into three bytes, the high one first. */
   const uint32_t depth = 0xABCDEFFFu;
   static const struct { unsigned format; uint32_t expect; } cases[] = {
      { 0x0, 0xAAAAAAAAu }, { 0x1, 0xABABABABu }, { 0x9, 0xCDCDCDCDu }, { 0xA, 0xEFEFEFEFu },
      { 0xB, 0xABABABCDu }, { 0xC, 0xCDCDCDEFu }, { 0x6, 0xABCDEFFFu },
   };
   for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      const gx_efb_copy copy = copy_of(cases[i].format, GX_EFB_Z24);
      GX_CHECK(convert(&copy, depth) == cases[i].expect);
   }
   gx_copy_uniforms u;
   gx_efb_copy copy = copy_of(0x6, GX_EFB_Z24);
   gx_copy_uniforms_from_copy(&copy, &u);
   GX_CHECK(u.taps[2] == 1.0f);
   copy = copy_of(0x6, GX_EFB_RGBA6);
   gx_copy_uniforms_from_copy(&copy, &u);
   GX_CHECK(u.taps[2] == 0.0f);
}

GX_TEST(copy_at_half_size_samples_the_middle_of_four_pixels)
{
   gx_efb_copy copy = copy_of(0x6, GX_EFB_RGBA6);
   copy.src_x = 32;
   copy.src_y = 66;
   gx_copy_uniforms u;
   gx_copy_uniforms_from_copy(&copy, &u);
   GX_CHECK(u.source[0] == 0.05f && u.source[1] == 0.125f && u.source[2] == 0.1f);
   GX_CHECK(u.taps[0] == 0.0f && u.taps[1] == 0.0f);
   copy.half_scale = true;
   copy.width = 65;
   gx_copy_uniforms_from_copy(&copy, &u);
   GX_CHECK(u.source[2] == 0.1f); /* 32 pixels wide: the last column is left out */
   GX_CHECK(u.taps[0] == 0.5f / 640.0f && u.taps[1] == 0.5f / 528.0f);
   /* The first output pixel's centre is a corner in the EFB. */
   const float x = (u.source[0] + 0.5f / 32.0f * u.source[2]) * 640.0f;
   GX_CHECK(fabsf(x - 33.0f) < 0.001f);
}

GX_TEST(copy_uniforms_are_little_endian_and_the_shader_fits)
{
   GX_CHECK(sizeof(gx_copy_uniforms) == GX_COPY_UNIFORM_BYTES);
   gx_copy_uniforms u;
   memset(&u, 0, sizeof(u));
   u.rows[0][0] = 1.0f;
   uint8_t bytes[GX_COPY_UNIFORM_BYTES];
   gx_copy_uniforms_write(&u, bytes);
   GX_CHECK(bytes[0] == 0 && bytes[1] == 0 && bytes[2] == 0x80 && bytes[3] == 0x3F);

   static char glsl[4096];
   size_t length = 0;
   GX_CHECK(gx_copy_pixel_glsl(glsl, sizeof(glsl), &length));
   GX_CHECK(length == strlen(glsl));
   GX_CHECK(!gx_copy_pixel_glsl(glsl, 100, NULL));
}
