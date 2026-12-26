/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief A short path from vertex bytes to frame vertices.
 */

#include "gx/vertex_loop.h"

#include <string.h>

#include "gx/draw.h"

/* Vertices whose words are gathered before any is used as a float. The
 * stream is seldom word aligned (a draw command is three bytes), and the
 * Wii U's CPU loads floats only from aligned words; loading a word just
 * stored would make it wait. */
#define BATCH 16u
/* Largest vertex: position, colour and eight coordinates. */
#define MAX_WORDS (3u + 1u + 2u * GX_XF_TEXGENS)

typedef union word
{
   uint32_t bits;
   float number;
} word;

static uint32_t
load_be32(const uint8_t *bytes)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
   struct unaligned
   {
      uint32_t value;
   } __attribute__((packed, may_alias));
   return ((const struct unaligned *) (const void *) bytes)->value;
#else
   return ((uint32_t) bytes[0] << 24) | ((uint32_t) bytes[1] << 16) |
          ((uint32_t) bytes[2] << 8) | (uint32_t) bytes[3];
#endif
}

/* 0xRRGGBBAA to the bytes R, G, B, A. */
static void
store_color(uint8_t out[4], uint32_t color)
{
   out[0] = (uint8_t) (color >> 24);
   out[1] = (uint8_t) (color >> 16);
   out[2] = (uint8_t) (color >> 8);
   out[3] = (uint8_t) color;
}

static bool
is_identity(const float m[3][3])
{
   for (unsigned r = 0; r < 3; r++) {
      for (unsigned c = 0; c < 3; c++) {
         if (m[r][c] != (r == c ? 1.0f : 0.0f)) {
            return false;
         }
      }
   }
   return true;
}

/* Channel 0 passes on a register or the vertex colour, and channel 1 is
 * not in use. */
static bool
prepare_color(gx_vertex_loop *loop, const gx_lighting *lighting)
{
   if (lighting->channels > 1u) {
      return false;
   }
   loop->vertex_mask = 0;
   loop->register_color = 0;
   if (lighting->channels == 0) {
      return true;
   }
   if (lighting->color[0].lit || lighting->alpha[0].lit) {
      return false;
   }
   loop->vertex_mask = (lighting->color[0].vertex_material ? 0xFFFFFF00u : 0u) |
                       (lighting->alpha[0].vertex_material ? 0x000000FFu : 0u);
   const uint8_t *material = lighting->material[0];
   loop->register_color = (((uint32_t) material[0] << 24) | ((uint32_t) material[1] << 16) |
                           ((uint32_t) material[2] << 8) | material[3]) &
                          ~loop->vertex_mask;
   return true;
}

bool
gx_vertex_loop_prepare(gx_vertex_loop *loop, const gx_vertex_format *format,
                       const gx_xf_state *xf, const gx_lighting *lighting,
                       const float clip[4][4])
{
   if (!prepare_color(loop, lighting)) {
      return false;
   }
   bool has_position = false;
   bool has_color = false;
   uint32_t texcoord_word[GX_VERTEX_TEXCOORDS];
   bool has_texcoord[GX_VERTEX_TEXCOORDS] = { false };
   uint32_t words = 0;
   for (unsigned i = 0; i < format->count; i++) {
      const unsigned attribute = format->attribute[i];
      const gx_attribute *a = &format->description[i];
      if (attribute < GX_ATTR_POS || a->source != GX_ATTR_DIRECT) {
         return false;
      }
      if (attribute == GX_ATTR_CLR0) {
         if (a->color_format != GX_COLOR_RGBA8888) {
            return false;
         }
         has_color = true;
         loop->color = words;
         words++;
         continue;
      }
      if (attribute == GX_ATTR_CLR1 || attribute == GX_ATTR_NRM ||
          a->component_format != GX_COMPONENT_F32) {
         return false;
      }
      if (attribute == GX_ATTR_POS) {
         has_position = true;
         loop->position = words;
         loop->has_z = a->components == 3;
      } else {
         if (a->components != 2) {
            return false;
         }
         has_texcoord[attribute - GX_ATTR_TEX0] = true;
         texcoord_word[attribute - GX_ATTR_TEX0] = words;
      }
      words += a->components;
   }
   if (!has_position || words > MAX_WORDS || words * 4u != format->size) {
      return false;
   }
   if (!has_color) {
      /* A missing colour is white. */
      loop->register_color |= loop->vertex_mask;
      loop->vertex_mask = 0;
      loop->color = 0;
   }
   loop->texgens = gx_xf_texgen_count(xf);
   for (unsigned t = 0; t < loop->texgens; t++) {
      unsigned source = 0;
      if (!gx_xf_texgen_matrix(xf, t, &source, loop->texgen[t].m) || !has_texcoord[source]) {
         return false;
      }
      loop->texgen[t].word = texcoord_word[source];
      loop->texgen[t].identity = is_identity(loop->texgen[t].m);
   }
   loop->words = words;
   memcpy(loop->clip, clip, sizeof(loop->clip));
   return true;
}

static void
convert(const gx_vertex_loop *loop, const word *in, uint32_t count, gx_frame_vertex *out,
        float (*texcoords)[3])
{
   const float(*m)[4] = loop->clip;
   for (uint32_t i = 0; i < count; i++, in += loop->words, out++) {
      const word *position = in + loop->position;
      const float x = position[0].number;
      const float y = position[1].number;
      const float z = loop->has_z ? position[2].number : 0.0f;
      out->position[0] = m[0][0] * x + m[0][1] * y + m[0][2] * z + m[0][3];
      out->position[1] = m[1][0] * x + m[1][1] * y + m[1][2] * z + m[1][3];
      out->position[2] = m[2][0] * x + m[2][1] * y + m[2][2] * z + m[2][3];
      out->position[3] = m[3][0] * x + m[3][1] * y + m[3][2] * z + m[3][3];
      store_color(out->color,
                  (in[loop->color].bits & loop->vertex_mask) | loop->register_color);
      memset(out->color1, 0, sizeof(out->color1));
      for (unsigned t = 0; t < loop->texgens; t++, texcoords++) {
         const float s = in[loop->texgen[t].word].number;
         const float u = in[loop->texgen[t].word + 1u].number;
         float *set = *texcoords;
         if (loop->texgen[t].identity) {
            set[0] = s;
            set[1] = u;
            set[2] = 1.0f;
            continue;
         }
         const float(*g)[3] = loop->texgen[t].m;
         set[0] = g[0][0] * s + g[0][1] * u + g[0][2];
         set[1] = g[1][0] * s + g[1][1] * u + g[1][2];
         set[2] = g[2][0] * s + g[2][1] * u + g[2][2];
      }
   }
}

void
gx_vertex_loop_run(const gx_vertex_loop *loop, const uint8_t *bytes, uint32_t count,
                   void *positions, float (*texcoords)[3])
{
   gx_frame_vertex *out = positions;
   word batch[BATCH * MAX_WORDS];
   while (count > 0) {
      const uint32_t vertices = count < BATCH ? count : BATCH;
      const uint32_t words = vertices * loop->words;
      for (uint32_t i = 0; i < words; i++) {
         batch[i].bits = load_be32(bytes + i * 4u);
      }
      convert(loop, batch, vertices, out, texcoords);
      bytes += words * 4u;
      out += vertices;
      texcoords += vertices * loop->texgens;
      count -= vertices;
   }
}
