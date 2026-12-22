/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Raw GX vertex decoding into normalized float attributes.
 */

#include "gx/vertex.h"

#include <string.h>

#define VAT_BYTE_DEQUANT 30
#define VAT_NORMAL_INDEX3 31

static unsigned component_bytes(unsigned format);
static unsigned color_bytes(unsigned format);

typedef struct reader
{
   const uint8_t *bytes;
   uint32_t length;
   uint32_t offset;
} reader;

static
bool
take(reader *r, uint32_t count, const uint8_t **out)
{
   if (r->length - r->offset < count) {
      return false;
   }
   *out = &r->bytes[r->offset];
   r->offset += count;
   return true;
}

static
bool
read_component(reader *r, unsigned format, float *out)
{
   const uint8_t *p = NULL;

   switch (format) {
   case GX_COMPONENT_U8:
      if (!take(r, 1, &p)) {
         return false;
      }
      *out = (float)p[0];
      return true;
   case GX_COMPONENT_S8:
      if (!take(r, 1, &p)) {
         return false;
      }
      *out = (float)(int8_t)p[0];
      return true;
   case GX_COMPONENT_U16:
      if (!take(r, 2, &p)) {
         return false;
      }
      *out = (float)((uint32_t)p[0] << 8 | p[1]);
      return true;
   case GX_COMPONENT_S16:
      if (!take(r, 2, &p)) {
         return false;
      }
      *out = (float)(int16_t)((uint16_t)p[0] << 8 | p[1]);
      return true;
   default: {
      /* Encodings 4-7 all read as a big-endian IEEE single. */
      uint32_t bits = 0;
      if (!take(r, 4, &p)) {
         return false;
      }
      for (unsigned i = 0; i < 4; i++) {
         bits = (bits << 8) | p[i];
      }
      memcpy(out, &bits, sizeof(*out));
      return true;
   }
   }
}

static
bool
is_integer_format(unsigned format)
{
   return format <= GX_COMPONENT_S16;
}

/* Read one component and apply the VAT fixed-point shift the way GX does:
 * 16-bit integers always take the shift, 8-bit integers only when the
 * byte-dequantize bit is set. Normals always take it: their fraction is
 * fixed by format (6 for s8, 14 for s16), not by the VAT. */
static
bool
read_scaled(reader *r, const gx_attribute *a, bool dequantize, bool normal, float *out)
{
   if (!read_component(r, a->component_format, out)) {
      return false;
   }
   if (is_integer_format(a->component_format) && a->fraction != 0 &&
       (dequantize || normal || a->component_format >= GX_COMPONENT_U16)) {
      *out /= (float)(1u << a->fraction);
   }
   return true;
}

static
bool
read_vector(reader *r, const gx_attribute *a, unsigned components, bool dequantize,
            bool normal, float *out)
{
   for (unsigned c = 0; c < components; c++) {
      if (!read_scaled(r, a, dequantize, normal, &out[c])) {
         return false;
      }
   }
   return true;
}

static
bool
read_color(reader *r, unsigned format, float *out)
{
   const uint8_t *p = NULL;

   switch (format) {
   case GX_COLOR_RGB565:
      if (!take(r, 2, &p)) {
         return false;
      }
      out[0] = (float)(p[0] >> 3) / 31.0f;
      out[1] = (float)(((p[0] & 7) << 3) | (p[1] >> 5)) / 63.0f;
      out[2] = (float)(p[1] & 31) / 31.0f;
      out[3] = 1.0f;
      return true;
   case GX_COLOR_RGB888:
      if (!take(r, 3, &p)) {
         return false;
      }
      out[0] = (float)p[0] / 255.0f;
      out[1] = (float)p[1] / 255.0f;
      out[2] = (float)p[2] / 255.0f;
      out[3] = 1.0f;
      return true;
   case GX_COLOR_RGB888X:
      if (!take(r, 4, &p)) {
         return false;
      }
      out[0] = (float)p[0] / 255.0f;
      out[1] = (float)p[1] / 255.0f;
      out[2] = (float)p[2] / 255.0f;
      out[3] = 1.0f;
      return true;
   default:
      break;
   }

   /* Remaining encodings pack four channels into 16, 18 or 32 bits. */
   uint32_t bits = 0;
   if (format == GX_COLOR_RGBA4444) {
      if (!take(r, 2, &p)) {
         return false;
      }
      bits = (uint32_t)p[0] << 8 | p[1];
      out[0] = (float)((bits >> 12) & 15) / 15.0f;
      out[1] = (float)((bits >> 8) & 15) / 15.0f;
      out[2] = (float)((bits >> 4) & 15) / 15.0f;
      out[3] = (float)(bits & 15) / 15.0f;
      return true;
   }
   if (format == GX_COLOR_RGBA6666) {
      if (!take(r, 3, &p)) {
         return false;
      }
      bits = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
      out[0] = (float)((bits >> 12) & 63) / 63.0f;
      out[1] = (float)((bits >> 6) & 63) / 63.0f;
      out[2] = (float)(bits & 63) / 63.0f;
      out[3] = (float)((bits >> 18) & 63) / 63.0f;
      return true;
   }
   if (format == GX_COLOR_RGBA8888) {
      if (!take(r, 4, &p)) {
         return false;
      }
      for (unsigned c = 0; c < 4; c++) {
         out[c] = (float)p[c] / 255.0f;
      }
      return true;
   }
   return false;
}

/* Decode one direct attribute at the reader. */
static
gx_vertex_status
decode_attribute(reader *r,
                 gx_attr attribute,
                 const gx_attribute *a,
                 bool dequantize,
                 gx_vertex *out)
{
   switch (attribute) {
   case GX_ATTR_POS:
      out->position[2] = 0.0f;
      if (!read_vector(r, a, a->components, dequantize, false, out->position)) {
         return GX_VERTEX_SHORT;
      }
      return GX_VERTEX_OK;
   case GX_ATTR_NRM:
      for (unsigned v = 0; v < a->components; v++) {
         if (!read_vector(r, a, GX_ATTR_MAX_COMPONENTS, dequantize, true, out->normals[v])) {
            return GX_VERTEX_SHORT;
         }
      }
      return GX_VERTEX_OK;
   case GX_ATTR_CLR0:
   case GX_ATTR_CLR1: {
      float *color = out->colors[attribute - GX_ATTR_CLR0];
      if (a->color_format > GX_COLOR_RGBA8888) {
         return GX_VERTEX_BAD_FORMAT;
      }
      if (!read_color(r, a->color_format, color)) {
         return GX_VERTEX_SHORT;
      }
      return GX_VERTEX_OK;
   }
   default: {
      const unsigned index = (unsigned)attribute - GX_ATTR_TEX0;
      out->texcoords[index][1] = 0.0f;
      if (!read_vector(r, a, a->components, dequantize, false, out->texcoords[index])) {
         return GX_VERTEX_SHORT;
      }
      return GX_VERTEX_OK;
   }
   }
}

/* Read an 8- or 16-bit big-endian array index from the vertex. */
static
bool
read_index(reader *r, unsigned source, uint32_t *index)
{
   const uint8_t *p = NULL;

   if (source == GX_ATTR_INDEX16) {
      if (!take(r, 2, &p)) {
         return false;
      }
      *index = (uint32_t)p[0] << 8 | p[1];
      return true;
   }
   if (!take(r, 1, &p)) {
      return false;
   }
   *index = p[0];
   return true;
}

/* Fetch `size` bytes of an array entry into a reader over guest memory. */
static
gx_vertex_status
fetch_entry(const gx_cp_state *state,
            gx_attr attribute,
            uint32_t index,
            uint32_t offset,
            uint32_t size,
            gx_memory_read read,
            void *user,
            reader *entry)
{
   const uint32_t address = gx_cp_array_base(state, attribute) +
                            index * gx_cp_array_stride(state, attribute) + offset;
   const uint8_t *bytes = read(user, address, size);
   if (bytes == NULL) {
      return GX_VERTEX_UNMAPPED;
   }
   entry->bytes = bytes;
   entry->length = size;
   entry->offset = 0;
   return GX_VERTEX_OK;
}

/* Normals with the VAT's index-3 bit carry one index per vector; vector n
 * comes from n * 3 components into the entry its own index selects. */
static
gx_vertex_status
decode_normal_index3(reader *r,
                     const gx_cp_state *state,
                     const gx_attribute *a,
                     bool dequantize,
                     gx_memory_read read,
                     void *user,
                     gx_vertex *out)
{
   const uint32_t vector_size = component_bytes(a->component_format) * GX_ATTR_MAX_COMPONENTS;

   for (unsigned v = 0; v < GX_ATTR_MAX_COMPONENTS; v++) {
      uint32_t index = 0;
      reader entry;
      if (!read_index(r, a->source, &index)) {
         return GX_VERTEX_SHORT;
      }
      const gx_vertex_status status =
         fetch_entry(state, GX_ATTR_NRM, index, v * vector_size, vector_size, read, user, &entry);
      if (status != GX_VERTEX_OK) {
         return status;
      }
      if (!read_vector(&entry, a, GX_ATTR_MAX_COMPONENTS, dequantize, true, out->normals[v])) {
         return GX_VERTEX_SHORT;
      }
   }
   return GX_VERTEX_OK;
}

/* Resolve one indexed attribute through guest memory and decode the entry
 * with the direct rules. */
static
gx_vertex_status
decode_indexed_attribute(reader *r,
                         const gx_cp_state *state,
                         unsigned vat,
                         gx_attr attribute,
                         const gx_attribute *a,
                         bool dequantize,
                         gx_memory_read read,
                         void *user,
                         gx_vertex *out)
{
   const bool three_vectors = (attribute == GX_ATTR_NRM) && a->components > 1;

   if (three_vectors && (state->vat[vat].group0 & (1u << VAT_NORMAL_INDEX3)) != 0) {
      return decode_normal_index3(r, state, a, dequantize, read, user, out);
   }

   uint32_t index = 0;
   if (!read_index(r, a->source, &index)) {
      return GX_VERTEX_SHORT;
   }
   uint32_t size = gx_vertex_array_entry_size(state, vat, attribute);
   if (three_vectors) {
      /* One index selects the normal, tangent and binormal together. */
      size *= GX_ATTR_MAX_COMPONENTS;
   }
   if (size == 0) {
      return GX_VERTEX_BAD_FORMAT;
   }

   reader entry;
   const gx_vertex_status status = fetch_entry(state, attribute, index, 0, size, read, user,
                                               &entry);
   if (status != GX_VERTEX_OK) {
      return status;
   }
   return decode_attribute(&entry, attribute, a, dequantize, out);
}

bool
gx_vertex_format_update(gx_vertex_format *format, const gx_cp_state *state, unsigned vat)
{
   if (format == NULL || state == NULL || vat >= GX_VAT_COUNT) {
      return false;
   }
   const gx_vat *table = &state->vat[vat];
   if (format->built && format->vcd_lo == state->vcd_lo && format->vcd_hi == state->vcd_hi &&
       format->vat.group0 == table->group0 && format->vat.group1 == table->group1 &&
       format->vat.group2 == table->group2) {
      return false;
   }
   format->built = true;
   format->vcd_lo = state->vcd_lo;
   format->vcd_hi = state->vcd_hi;
   format->vat = *table;
   format->size = gx_cp_vertex_size(state, vat);
   format->dequantize = (table->group0 & (1u << VAT_BYTE_DEQUANT)) != 0;
   format->count = 0;
   for (unsigned index = 0; index < GX_ATTR_COUNT; index++) {
      if (gx_cp_attribute(state, vat, (gx_attr)index, &format->description[format->count])) {
         format->attribute[format->count++] = (uint8_t)index;
      }
   }
   return true;
}

gx_vertex_status
gx_vertex_decode_format(const gx_vertex_format *format,
                        const gx_cp_state *state,
                        unsigned vat,
                        const uint8_t *bytes,
                        uint32_t length,
                        gx_memory_read read,
                        void *user,
                        gx_vertex *out)
{
   if (format == NULL || state == NULL || out == NULL || vat >= GX_VAT_COUNT ||
       (bytes == NULL && length != 0)) {
      return GX_VERTEX_INVALID_ARGUMENT;
   }

   memset(out, 0, sizeof(*out));
   reader r = { bytes, length, 0 };

   for (unsigned i = 0; i < format->count; i++) {
      const gx_attr attribute = (gx_attr)format->attribute[i];
      const gx_attribute *a = &format->description[i];
      out->present[attribute] = true;

      if (attribute <= GX_ATTR_TEX7MTXIDX) {
         const uint8_t *p = NULL;
         if (!take(&r, 1, &p)) {
            return GX_VERTEX_SHORT;
         }
         out->matrix_index[attribute] = p[0];
         continue;
      }

      gx_vertex_status status;
      if (a->source == GX_ATTR_DIRECT) {
         status = decode_attribute(&r, attribute, a, format->dequantize, out);
      } else if (read == NULL) {
         /* Without memory the entry cannot be resolved. */
         status = GX_VERTEX_INDEXED;
      } else {
         status = decode_indexed_attribute(&r, state, vat, attribute, a, format->dequantize,
                                           read, user, out);
      }
      if (status != GX_VERTEX_OK) {
         return status;
      }
   }

   return GX_VERTEX_OK;
}

gx_vertex_status
gx_vertex_decode_indexed(const gx_cp_state *state,
                         unsigned vat,
                         const uint8_t *bytes,
                         uint32_t length,
                         gx_memory_read read,
                         void *user,
                         gx_vertex *out)
{
   gx_vertex_format format = { .built = false };
   gx_vertex_format_update(&format, state, vat);
   return gx_vertex_decode_format(&format, state, vat, bytes, length, read, user, out);
}

gx_vertex_status
gx_vertex_decode(const gx_cp_state *state,
                 unsigned vat,
                 const uint8_t *bytes,
                 uint32_t length,
                 gx_vertex *out)
{
   return gx_vertex_decode_indexed(state, vat, bytes, length, NULL, NULL, out);
}

uint32_t
gx_vertex_array_entry_size(const gx_cp_state *state, unsigned vat, gx_attr attribute)
{
   gx_attribute a;

   if (attribute <= GX_ATTR_TEX7MTXIDX || attribute >= GX_ATTR_COUNT ||
       !gx_cp_attribute(state, vat, attribute, &a) || a.source == GX_ATTR_NONE) {
      return 0;
   }

   switch (attribute) {
   case GX_ATTR_POS:
      return component_bytes(a.component_format) * a.components;
   case GX_ATTR_NRM:
      /* Each entry is one vector; three indices select three entries. */
      return component_bytes(a.component_format) * GX_ATTR_MAX_COMPONENTS;
   default:
      /* Colors and texture coordinates decode exactly as the direct form. */
      if (attribute == GX_ATTR_CLR0 || attribute == GX_ATTR_CLR1) {
         return a.color_format > GX_COLOR_RGBA8888 ? 0 : color_bytes(a.color_format);
      }
      return component_bytes(a.component_format) * a.components;
   }
}


static
unsigned
component_bytes(unsigned format)
{
   switch (format) {
   case GX_COMPONENT_U8:
   case GX_COMPONENT_S8:
      return 1;
   case GX_COMPONENT_U16:
   case GX_COMPONENT_S16:
      return 2;
   default:
      return 4;
   }
}

static
unsigned
color_bytes(unsigned format)
{
   switch (format) {
   case GX_COLOR_RGB565:
   case GX_COLOR_RGBA4444:
      return 2;
   case GX_COLOR_RGB888:
   case GX_COLOR_RGBA6666:
      return 3;
   case GX_COLOR_RGB888X:
   case GX_COLOR_RGBA8888:
      return 4;
   default:
      return 0;
   }
}
