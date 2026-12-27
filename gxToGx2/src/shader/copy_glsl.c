/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "gx/copy_glsl.h"

#include <stdio.h>
#include <string.h>

#include "gx/efb_textures.h"
#include "gx/screen.h"
#include "gx/tev_glsl.h"

enum { R, G, B, A };

/* Source channel of each output channel, by copy format. For depth R, G and B
 * are its high, middle and low byte. */
static const uint8_t k_channels[13][4] = {
   [0x0] = { R, R, R, R }, /* R4, I4, Z4 */
   [0x1] = { R, R, R, R }, /* Z8 */
   [0x2] = { R, R, R, A }, /* RA4, IA4 */
   [0x3] = { R, R, R, A }, /* RA8, IA8 */
   [0x4] = { R, G, B, A }, /* RGB565 */
   [0x5] = { R, G, B, A }, /* RGB5A3 */
   [0x6] = { R, G, B, A }, /* RGBA8, YUVA8, Z24X8 */
   [0x7] = { A, A, A, A }, /* A8 */
   [0x8] = { R, R, R, R }, /* R8 */
   [0x9] = { G, G, G, G }, /* G8, Z8M */
   [0xA] = { B, B, B, B }, /* B8, Z8L */
   [0xB] = { R, R, R, G }, /* RG8, Z16 */
   [0xC] = { G, G, G, B }, /* GB8, Z16L */
};

/* Colour to Y, U and V, in 1/256, and what is added. */
static const float k_yuv[3][3] = {
   { 66.0f, 129.0f, 25.0f },
   { -38.0f, -74.0f, 112.0f },
   { 112.0f, -94.0f, -18.0f },
};
static const float k_yuv_offset[3] = { 16.0f, 128.0f, 128.0f };

void
gx_copy_uniforms_from_copy(const gx_efb_copy *copy, gx_copy_uniforms *out)
{
   memset(out, 0, sizeof(*out));
   const uint8_t format = gx_efb_copy_texture_format(copy);
   const bool depth = gx_efb_copy_is_depth(copy);
   const bool yuv = !depth && copy->intensity_fmt && copy->auto_conv;
   const bool alpha = !depth && copy->efb_format == GX_EFB_RGBA6;
   const bool four_bits = format == 0x0u || format == 0x2u;
   for (unsigned c = 0; c < 4u; c++) {
      const unsigned from = k_channels[format < 13u ? format : 6u][c];
      if (from == A && !alpha) {
         out->offset[c] = 255.0f; /* Nothing else has alpha: it reads opaque. */
      } else if (from != A && yuv) {
         for (unsigned i = 0; i < 3u; i++) {
            out->rows[c][i] = k_yuv[from][i] / 256.0f;
         }
         out->offset[c] = k_yuv_offset[from];
      } else {
         out->rows[c][from] = 1.0f;
      }
      out->drop[c] = four_bits ? 16.0f : 1.0f;
      out->top[c] = four_bits ? 15.0f : 255.0f;
   }
   /* Whole output pixels: an odd line or column at the end is left out. */
   uint32_t width = copy->width;
   uint32_t height = copy->height;
   if (copy->half_scale) {
      width = width > 1u ? width & ~1u : 1u;
      height = height > 1u ? height & ~1u : 1u;
      out->taps[0] = 0.5f / (float) GX_SCREEN_EFB_WIDTH;
      out->taps[1] = 0.5f / (float) GX_SCREEN_EFB_HEIGHT;
   }
   out->source[0] = (float) copy->src_x / (float) GX_SCREEN_EFB_WIDTH;
   out->source[1] = (float) copy->src_y / (float) GX_SCREEN_EFB_HEIGHT;
   out->source[2] = (float) width / (float) GX_SCREEN_EFB_WIDTH;
   out->source[3] = (float) height / (float) GX_SCREEN_EFB_HEIGHT;
   out->taps[2] = depth ? 1.0f : 0.0f;
}

void
gx_copy_uniforms_write(const gx_copy_uniforms *uniforms, uint8_t out[GX_COPY_UNIFORM_BYTES])
{
   uint32_t words[GX_COPY_UNIFORM_BYTES / 4u];
   memcpy(words, uniforms, sizeof(words));
   for (unsigned i = 0; i < GX_COPY_UNIFORM_BYTES / 4u; i++) {
      out[i * 4u] = (uint8_t) words[i];
      out[i * 4u + 1u] = (uint8_t) (words[i] >> 8);
      out[i * 4u + 2u] = (uint8_t) (words[i] >> 16);
      out[i * 4u + 3u] = (uint8_t) (words[i] >> 24);
   }
}

bool
gx_copy_pixel_glsl(char *out, size_t size, size_t *length)
{
   if (!out || size == 0) {
      return false;
   }
   const int n = snprintf(
      out, size,
      "#version 450\n"
      "// A part of the EFB as a texture (gx/copy_glsl.h)\n"
      "layout(binding = 0) uniform sampler2D efb;\n"
      "layout(binding = %u, std140) uniform CopyState {\n"
      "   vec4 rows[4];\n"
      "   vec4 offset;\n"
      "   vec4 drop;\n"
      "   vec4 top;\n"
      "   vec4 source;\n"
      "   vec4 taps;\n"
      "};\n"
      "layout(location = %u) in vec3 coord0;\n"
      "layout(location = 0) out vec4 frag_color;\n"
      "void main()\n"
      "{\n"
      "   vec2 at = source.xy + coord0.xy * source.zw;\n"
      "   // The same pixel four times, or a square of four for half size.\n"
      "   vec4 texel = ((texture(efb, at - taps.xy) + texture(efb, at + taps.xy)) +\n"
      "                 (texture(efb, at + vec2(taps.x, -taps.y)) +\n"
      "                  texture(efb, at + vec2(-taps.x, taps.y)))) * 0.25;\n"
      "   if (taps.z > 0.5) {\n"
      "      // 24 bits of depth as three bytes, the high one first.\n"
      "      float depth = min(floor(texel.r * 16777216.0), 16777215.0);\n"
      "      float high = floor(depth / 65536.0);\n"
      "      float low = depth - high * 65536.0;\n"
      "      float middle = floor(low / 256.0);\n"
      "      texel = vec4(high, middle, low - middle * 256.0, 255.0);\n"
      "   } else {\n"
      "      texel = texel * 255.0;\n"
      "   }\n"
      "   vec4 value = vec4(dot(rows[0], texel), dot(rows[1], texel),\n"
      "                     dot(rows[2], texel), dot(rows[3], texel)) + offset;\n"
      "   value = clamp(floor(value + 0.5), 0.0, 255.0);\n"
      "   frag_color = floor(value / drop) / top;\n"
      "}\n",
      GX_COPY_UNIFORM_BINDING, GX_TEV_LOCATION_COORD0);
   if (n < 0 || (size_t) n >= size) {
      return false;
   }
   if (length) {
      *length = (size_t) n;
   }
   return true;
}
