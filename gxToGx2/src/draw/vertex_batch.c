/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Vertices in arrays, of any number format, a batch at a time.
 */

#include "gx/vertex_batch.h"

#include <math.h>
#include <string.h>

#include "gx/draw.h"

#define BATCH 16u
#define INPUT_POSITION 0u
#define INPUT_NORMAL 1u
#define INPUT_TEXCOORD0 2u

typedef struct inputs
{
   /* One more than a vertex carries: zeros, for what it lacks. */
   float vector[GX_BATCH_INPUTS + 1u][BATCH][3];
   float unit[GX_XF_TEXGENS][BATCH][3];
   uint32_t color[BATCH];
} inputs;

static uint32_t
load_be16(const uint8_t *bytes)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
   struct unaligned
   {
      uint16_t value;
   } __attribute__((packed, may_alias));
   return ((const struct unaligned *) (const void *) bytes)->value;
#else
   return ((uint32_t) bytes[0] << 8) | (uint32_t) bytes[1];
#endif
}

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
   return (load_be16(bytes) << 16) | load_be16(bytes + 2);
#endif
}

/* 1 / sqrt(square) for a square above 0. The Wii U has no square root
 * instruction, and the C library's takes longer than the rest of a vertex. */
static float
inverse_root(float square)
{
#if defined(__PPC__) || defined(__powerpc__)
   if (square > 1e-30f && square < 1e30f) {
      const double x = square;
      double estimate;
      __asm__("frsqrte %0,%1" : "=f"(estimate) : "f"(x));
      /* 12 bits, doubled by each step. */
      estimate *= 0.5 * (3.0 - x * estimate * estimate);
      estimate *= 0.5 * (3.0 - x * estimate * estimate);
      return (float) estimate;
   }
#endif
   return 1.0f / sqrtf(square);
}

static uint32_t
component_size(unsigned format)
{
   return format <= GX_COMPONENT_S8 ? 1u : format <= GX_COMPONENT_S16 ? 2u : 4u;
}

/* Bytes of a colour; 0 for the encodings that mean nothing. */
static uint32_t
color_size(unsigned format)
{
   static const uint8_t sizes[8] = {
      [GX_COLOR_RGB565] = 2,   [GX_COLOR_RGB888] = 3,   [GX_COLOR_RGB888X] = 4,
      [GX_COLOR_RGBA4444] = 2, [GX_COLOR_RGBA6666] = 3, [GX_COLOR_RGBA8888] = 4,
   };
   return sizes[format & 7u];
}

/* Fields of 5 and 6 bits as 8, rounded to the nearest. */
static uint32_t
expand5(uint32_t value)
{
   return ((value & 31u) * 527u + 23u) >> 6;
}

static uint32_t
expand6(uint32_t value)
{
   return ((value & 63u) * 259u + 33u) >> 6;
}

/* A colour as 0xRRGGBBAA. */
static uint32_t
load_color(const uint8_t *p, unsigned format)
{
   uint32_t v;
   switch (format) {
   case GX_COLOR_RGB565:
      v = load_be16(p);
      return expand5(v >> 11) << 24 | expand6(v >> 5) << 16 | expand5(v) << 8 | 0xFFu;
   case GX_COLOR_RGB888:
   case GX_COLOR_RGB888X:
      return load_be16(p) << 16 | (uint32_t) p[2] << 8 | 0xFFu;
   case GX_COLOR_RGBA4444:
      v = load_be16(p);
      v = (v & 0xF000u) << 12 | (v & 0xF00u) << 8 | (v & 0xF0u) << 4 | (v & 0xFu);
      return v * 17u;
   case GX_COLOR_RGBA6666:
      v = load_be16(p) << 8 | p[2];
      return expand6(v >> 18) << 24 | expand6(v >> 12) << 16 | expand6(v >> 6) << 8 |
             expand6(v);
   default:
      return load_be32(p);
   }
}

/* Find the attribute's entries: the part of its array the draw uses, as one
 * piece of host memory. `size` is an entry's. */
static bool
find_entries(gx_batch_attribute *a, const gx_cp_state *cp, gx_attr attribute, uint32_t size,
             const uint8_t *bytes, uint32_t vertex_size, uint32_t count,
             gx_memory_read read, void *user)
{
   uint32_t low = UINT32_MAX;
   uint32_t high = 0;
   const uint8_t *at = bytes + a->offset;
   if (a->source == GX_ATTR_INDEX16) {
      for (uint32_t i = 0; i < count; i++, at += vertex_size) {
         const uint32_t index = load_be16(at);
         low = index < low ? index : low;
         high = index > high ? index : high;
      }
   } else {
      for (uint32_t i = 0; i < count; i++, at += vertex_size) {
         const uint32_t index = *at;
         low = index < low ? index : low;
         high = index > high ? index : high;
      }
   }
   a->first = low;
   a->stride = gx_cp_array_stride(cp, attribute);
   const uint64_t start =
      gx_cp_array_base(cp, attribute) + (uint64_t) low * a->stride;
   const uint32_t length = (high - low) * a->stride + size;
   if (start + length > UINT32_MAX) {
      return false;
   }
   a->entries = read(user, (uint32_t) start, length);
   return a->entries != NULL;
}

/* p x m, both 3x4 with a last row of 0 0 0 1. */
static void
combine(const float p[3][4], const float m[3][4], float out[3][4])
{
   for (unsigned r = 0; r < 3; r++) {
      for (unsigned c = 0; c < 4; c++) {
         out[r][c] = p[r][0] * m[0][c] + p[r][1] * m[1][c] + p[r][2] * m[2][c];
      }
      out[r][3] += p[r][3];
   }
}

static bool
prepare_texgens(gx_vertex_batch *batch, const gx_xf_state *xf, const bool *present)
{
   batch->texgens = gx_xf_texgen_count(xf);
   for (unsigned t = 0; t < batch->texgens; t++) {
      gx_batch_texgen *g = &batch->texgen[t];
      gx_xf_texgen_source source;
      if (!gx_xf_texgen_describe(xf, t, &source, g->m, g->post)) {
         return false;
      }
      switch (source.attribute) {
      case GX_ATTR_POS:
         g->input = INPUT_POSITION;
         break;
      case GX_ATTR_NRM:
         g->input = INPUT_NORMAL;
         break;
      default:
         g->input = (uint8_t) (INPUT_TEXCOORD0 + (source.attribute - GX_ATTR_TEX0));
         break;
      }
      if (!present[g->input]) {
         g->input = GX_BATCH_INPUTS;
      }
      g->third = source.third;
      g->normalize = source.normalize;
      g->same_unit = (uint8_t) t;
      if (!source.normalize) {
         if (source.dual) {
            float first[3][4];
            memcpy(first, g->m, sizeof(first));
            combine((const float(*)[4]) g->post, (const float(*)[4]) first, g->m);
         }
         continue;
      }
      for (unsigned e = 0; e < t; e++) {
         const gx_batch_texgen *other = &batch->texgen[e];
         if (other->normalize && other->input == g->input && other->third == g->third &&
             memcmp(other->m, g->m, sizeof(g->m)) == 0) {
            g->same_unit = other->same_unit;
            break;
         }
      }
   }
   return true;
}

bool
gx_vertex_batch_prepare(gx_vertex_batch *batch, const gx_vertex_format *format,
                        const gx_cp_state *cp, const gx_xf_state *xf,
                        const gx_lighting *lighting, const uint8_t *bytes, uint32_t count,
                        gx_memory_read read, void *user)
{
   if (!gx_lighting_unlit(lighting, &batch->vertex_mask, &batch->register_color)) {
      return false;
   }
   bool present[GX_BATCH_INPUTS] = { false };
   bool colored = false;
   uint32_t offset = 0;
   batch->attributes = 0;
   batch->matrix_index = false;
   batch->has_color = false;
   for (unsigned i = 0; i < format->count; i++) {
      const gx_attr attribute = (gx_attr) format->attribute[i];
      const gx_attribute *d = &format->description[i];
      if (attribute == GX_ATTR_POSMTXIDX) {
         batch->matrix_index = true;
         offset++;
         continue;
      }
      if (attribute < GX_ATTR_POS || attribute == GX_ATTR_CLR1) {
         return false;
      }
      gx_batch_attribute a = { .source = d->source, .offset = offset, .scale = 1.0f };
      uint32_t size;
      if (attribute == GX_ATTR_CLR0) {
         a.format = d->color_format;
         size = color_size(a.format);
         if (size == 0) {
            return false;
         }
         colored = true;
      } else {
         if (attribute == GX_ATTR_NRM) {
            if (d->components != 1) {
               return false;
            }
            a.input = INPUT_NORMAL;
            a.components = 3;
         } else {
            a.input = (uint8_t) (attribute == GX_ATTR_POS
                                    ? INPUT_POSITION
                                    : INPUT_TEXCOORD0 + (attribute - GX_ATTR_TEX0));
            a.components = d->components;
         }
         a.format = d->component_format;
         size = component_size(a.format) * a.components;
         /* As in gx/vertex.h: bytes take the shift only if the VAT says so. */
         if (a.format <= GX_COMPONENT_S16 &&
             (format->dequantize || attribute == GX_ATTR_NRM ||
              a.format >= GX_COMPONENT_U16)) {
            a.scale = 1.0f / (float) (1u << d->fraction);
         }
         present[a.input] = true;
      }
      offset += a.source == GX_ATTR_DIRECT ? size : a.source == GX_ATTR_INDEX16 ? 2u : 1u;
      if (attribute == GX_ATTR_CLR0 && batch->vertex_mask == 0) {
         continue; /* nothing uses it */
      }
      if (a.source != GX_ATTR_DIRECT &&
          (!read || !find_entries(&a, cp, attribute, size, bytes, format->size, count, read,
                                  user))) {
         return false;
      }
      if (attribute == GX_ATTR_CLR0) {
         batch->color = a;
         batch->has_color = true;
      } else {
         batch->attribute[batch->attributes++] = a;
      }
   }
   if (!present[INPUT_POSITION] || offset != format->size) {
      return false;
   }
   if (!colored) {
      /* A missing colour is white. */
      batch->register_color |= batch->vertex_mask;
      batch->vertex_mask = 0;
   }
   batch->size = format->size;
   return prepare_texgens(batch, xf, present);
}

/* Where the attribute's value is for each vertex. */
static void
locate(const gx_batch_attribute *a, const uint8_t *bytes, uint32_t size, uint32_t count,
       const uint8_t *at[BATCH])
{
   bytes += a->offset;
   if (a->source == GX_ATTR_DIRECT) {
      for (uint32_t i = 0; i < count; i++, bytes += size) {
         at[i] = bytes;
      }
   } else if (a->source == GX_ATTR_INDEX16) {
      for (uint32_t i = 0; i < count; i++, bytes += size) {
         at[i] = a->entries + (load_be16(bytes) - a->first) * a->stride;
      }
   } else {
      for (uint32_t i = 0; i < count; i++, bytes += size) {
         at[i] = a->entries + (*bytes - a->first) * a->stride;
      }
   }
}

static void
gather(const gx_batch_attribute *a, const uint8_t *const at[BATCH], uint32_t count,
       float (*out)[3])
{
   const unsigned components = a->components;
   const float scale = a->scale;
   for (unsigned c = components; c < 3; c++) {
      for (uint32_t i = 0; i < count; i++) {
         out[i][c] = 0.0f;
      }
   }
   switch (a->format) {
   case GX_COMPONENT_U8:
      for (uint32_t i = 0; i < count; i++) {
         for (unsigned c = 0; c < components; c++) {
            out[i][c] = (float) at[i][c] * scale;
         }
      }
      break;
   case GX_COMPONENT_S8:
      for (uint32_t i = 0; i < count; i++) {
         for (unsigned c = 0; c < components; c++) {
            out[i][c] = (float) (int8_t) at[i][c] * scale;
         }
      }
      break;
   case GX_COMPONENT_U16:
      for (uint32_t i = 0; i < count; i++) {
         for (unsigned c = 0; c < components; c++) {
            out[i][c] = (float) load_be16(at[i] + c * 2u) * scale;
         }
      }
      break;
   case GX_COMPONENT_S16:
      for (uint32_t i = 0; i < count; i++) {
         for (unsigned c = 0; c < components; c++) {
            out[i][c] = (float) (int16_t) load_be16(at[i] + c * 2u) * scale;
         }
      }
      break;
   default:
      /* Moved as words: the Wii U loads floats only from aligned addresses.
       * They are used a batch later, when the stores are done. */
      for (uint32_t i = 0; i < count; i++) {
         for (unsigned c = 0; c < components; c++) {
            const uint32_t bits = load_be32(at[i] + c * 4u);
            memcpy(&out[i][c], &bits, sizeof(bits));
         }
      }
      break;
   }
}

static void
transform(const float m[4][4], const float *p, float out[4])
{
   const float x = p[0];
   const float y = p[1];
   const float z = p[2];
   out[0] = m[0][0] * x + m[0][1] * y + m[0][2] * z + m[0][3];
   out[1] = m[1][0] * x + m[1][1] * y + m[1][2] * z + m[1][3];
   out[2] = m[2][0] * x + m[2][1] * y + m[2][2] * z + m[2][3];
   out[3] = m[3][0] * x + m[3][1] * y + m[3][2] * z + m[3][3];
}

/* `out` steps by `step` vectors, so that it can be one of several sets. */
static void
multiply(const float m[3][4], const float (*in)[3], bool third, uint32_t count,
         float (*out)[3], unsigned step)
{
   if (third) {
      for (uint32_t i = 0; i < count; i++, out += step) {
         const float a = in[i][0];
         const float b = in[i][1];
         const float c = in[i][2];
         (*out)[0] = m[0][0] * a + m[0][1] * b + m[0][2] * c + m[0][3];
         (*out)[1] = m[1][0] * a + m[1][1] * b + m[1][2] * c + m[1][3];
         (*out)[2] = m[2][0] * a + m[2][1] * b + m[2][2] * c + m[2][3];
      }
      return;
   }
   const float add[3] = { m[0][2] + m[0][3], m[1][2] + m[1][3], m[2][2] + m[2][3] };
   for (uint32_t i = 0; i < count; i++, out += step) {
      const float a = in[i][0];
      const float b = in[i][1];
      (*out)[0] = m[0][0] * a + m[0][1] * b + add[0];
      (*out)[1] = m[1][0] * a + m[1][1] * b + add[1];
      (*out)[2] = m[2][0] * a + m[2][1] * b + add[2];
   }
}

static void
normalize(float (*vectors)[3], uint32_t count)
{
   for (uint32_t i = 0; i < count; i++) {
      float *v = vectors[i];
      const float square = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
      if (square > 0.0f) {
         const float factor = inverse_root(square);
         v[0] *= factor;
         v[1] *= factor;
         v[2] *= factor;
      }
   }
}

static void
convert(const gx_vertex_batch *batch, const uint8_t *bytes, uint32_t count,
        const float (*clip)[4][4], inputs *in, gx_frame_vertex *out, float (*texcoords)[3])
{
   const uint8_t *at[BATCH];
   for (unsigned n = 0; n < batch->attributes; n++) {
      const gx_batch_attribute *a = &batch->attribute[n];
      locate(a, bytes, batch->size, count, at);
      gather(a, at, count, in->vector[a->input]);
   }
   if (batch->has_color) {
      locate(&batch->color, bytes, batch->size, count, at);
      for (uint32_t i = 0; i < count; i++) {
         in->color[i] = load_color(at[i], batch->color.format);
      }
   }
   for (uint32_t i = 0; i < count; i++) {
      const unsigned matrix = batch->matrix_index ? bytes[i * batch->size] & 0x3Fu : 0u;
      transform(clip[matrix], in->vector[INPUT_POSITION][i], out[i].position);
      const uint32_t color = (in->color[i] & batch->vertex_mask) | batch->register_color;
      out[i].color[0] = (uint8_t) (color >> 24);
      out[i].color[1] = (uint8_t) (color >> 16);
      out[i].color[2] = (uint8_t) (color >> 8);
      out[i].color[3] = (uint8_t) color;
      memset(out[i].color1, 0, sizeof(out[i].color1));
   }
   for (unsigned t = 0; t < batch->texgens; t++) {
      const gx_batch_texgen *g = &batch->texgen[t];
      const float(*source)[3] = (const float(*)[3]) in->vector[g->input];
      if (!g->normalize) {
         multiply(g->m, source, g->third, count, texcoords + t, batch->texgens);
         continue;
      }
      if (g->same_unit == t) {
         multiply(g->m, source, g->third, count, in->unit[t], 1);
         normalize(in->unit[t], count);
      }
      multiply(g->post, (const float(*)[3]) in->unit[g->same_unit], true, count,
               texcoords + t, batch->texgens);
   }
}

void
gx_vertex_batch_run(const gx_vertex_batch *batch, const uint8_t *bytes, uint32_t count,
                    const float (*clip)[4][4], void *positions, float (*texcoords)[3])
{
   gx_frame_vertex *out = positions;
   inputs in;
   memset(in.vector[GX_BATCH_INPUTS], 0, sizeof(in.vector[GX_BATCH_INPUTS]));
   memset(in.color, 0, sizeof(in.color));
   while (count > 0) {
      const uint32_t vertices = count < BATCH ? count : BATCH;
      convert(batch, bytes, vertices, clip, &in, out, texcoords);
      bytes += vertices * batch->size;
      out += vertices;
      texcoords += vertices * batch->texgens;
      count -= vertices;
   }
}
