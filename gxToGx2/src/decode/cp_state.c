/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief GX command processor state: descriptors, VATs and vertex sizing.
 */

#include "gx/cp_state.h"

#include <string.h>

/* VCD_LO fields; bits 0-8 enable the nine matrix index bytes. */
#define VCD_MTXIDX_ENABLE_MASK 0x1FF
#define VCD_POS_SHIFT 9
#define VCD_NRM_SHIFT 11
#define VCD_CLR0_SHIFT 13
#define VCD_CLR1_SHIFT 15
#define VCD_TEXCOORD_SHIFT(n) ((n) * 2)

/* CP sub-command groups (bits 7-4 of the sub-command byte). */
#define CP_GROUP_MASK 0xF0
#define CP_INDEX_MASK 0x0F
#define CP_VAT_MASK 0x07
#define CP_MATINDEX_A 0x30
#define CP_MATINDEX_B 0x40
#define CP_VCD_LO 0x50
#define CP_VCD_HI 0x60
#define CP_VAT_A 0x70
#define CP_VAT_B 0x80
#define CP_VAT_C 0x90
#define CP_ARRAY_BASE 0xA0
#define CP_ARRAY_STRIDE 0xB0

/* VAT A fields. */
#define VAT_POS_ELEMENTS 0
#define VAT_POS_FORMAT 1
#define VAT_POS_FRAC 4
#define VAT_NRM_ELEMENTS 9
#define VAT_NRM_FORMAT 10
#define VAT_CLR0_ELEMENTS 13
#define VAT_CLR0_FORMAT 14
#define VAT_CLR1_ELEMENTS 17
#define VAT_CLR1_FORMAT 18
#define VAT_TEX0_ELEMENTS 21
#define VAT_TEX0_FORMAT 22
#define VAT_TEX0_FRAC 25
#define VAT_NORMAL_INDEX3 31

/* VAT B and C texcoord fields. */
#define VAT_TEX1_ELEMENTS 0
#define VAT_TEX1_FORMAT 1
#define VAT_TEX1_FRAC 4
#define VAT_TEX2_ELEMENTS 9
#define VAT_TEX2_FORMAT 10
#define VAT_TEX2_FRAC 13
#define VAT_TEX3_ELEMENTS 18
#define VAT_TEX3_FORMAT 19
#define VAT_TEX3_FRAC 22
#define VAT_TEX4_ELEMENTS 27
#define VAT_TEX4_FORMAT 28
#define VAT_TEX5_ELEMENTS 5
#define VAT_TEX5_FORMAT 6
#define VAT_TEX5_FRAC 9
#define VAT_TEX6_ELEMENTS 14
#define VAT_TEX6_FORMAT 15
#define VAT_TEX6_FRAC 18
#define VAT_TEX7_ELEMENTS 23
#define VAT_TEX7_FORMAT 24
#define VAT_TEX7_FRAC 27

/**
 * Where one texture coordinate's VAT fields live.
 * texcoord 4 spans VAT B (elements/format) and VAT C (fraction).
 */
typedef struct texcoord_layout {
   uint8_t elements_group; /**< VAT group holding the element-count bit. */
   uint8_t elements_shift;
   uint8_t format_group;  /**< VAT group holding the 3-bit component format. */
   uint8_t format_shift;
   uint8_t fraction_group; /**< VAT group holding the 5-bit fixed-point shift. */
   uint8_t fraction_shift;
} texcoord_layout;

static const texcoord_layout s_texcoord_layout[8] = {
   {0, VAT_TEX0_ELEMENTS, 0, VAT_TEX0_FORMAT, 0, VAT_TEX0_FRAC},
   {1, VAT_TEX1_ELEMENTS, 1, VAT_TEX1_FORMAT, 1, VAT_TEX1_FRAC},
   {1, VAT_TEX2_ELEMENTS, 1, VAT_TEX2_FORMAT, 1, VAT_TEX2_FRAC},
   {1, VAT_TEX3_ELEMENTS, 1, VAT_TEX3_FORMAT, 1, VAT_TEX3_FRAC},
   {1, VAT_TEX4_ELEMENTS, 1, VAT_TEX4_FORMAT, 2, 0},
   {2, VAT_TEX5_ELEMENTS, 2, VAT_TEX5_FORMAT, 2, VAT_TEX5_FRAC},
   {2, VAT_TEX6_ELEMENTS, 2, VAT_TEX6_FORMAT, 2, VAT_TEX6_FRAC},
   {2, VAT_TEX7_ELEMENTS, 2, VAT_TEX7_FORMAT, 2, VAT_TEX7_FRAC},
};

static
uint32_t
bits(uint32_t word, unsigned shift, unsigned width)
{
   return (word >> shift) & ((1u << width) - 1u);
}

static
uint32_t
vat_group(const gx_vat *table, unsigned group)
{
   switch (group) {
   case 1:
      return table->group1;
   case 2:
      return table->group2;
   default:
      return table->group0;
   }
}

static
unsigned
component_size(unsigned format)
{
   switch (format) {
   case GX_COMPONENT_U8:
   case GX_COMPONENT_S8:
      return 1;
   case GX_COMPONENT_U16:
   case GX_COMPONENT_S16:
      return 2;
   default:
      /* Encodings 4-7 all occupy four bytes per component. */
      return 4;
   }
}

static
unsigned
color_size(unsigned format)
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

static
unsigned
index_size(unsigned source)
{
   return (source == GX_ATTR_INDEX16) ? 2 : 1;
}

static
unsigned
count_bits(uint32_t value)
{
   unsigned count = 0;
   while (value != 0) {
      count += value & 1u;
      value >>= 1;
   }
   return count;
}

void
gx_cp_reset(gx_cp_state *state)
{
   if (state != NULL) {
      memset(state, 0, sizeof(*state));
   }
}

bool
gx_cp_load(gx_cp_state *state, uint8_t command, uint32_t value)
{
   if (state == NULL) {
      return false;
   }

   const uint8_t group = command & CP_GROUP_MASK;
   const uint8_t index = command & CP_INDEX_MASK;

   switch (group) {
   case CP_MATINDEX_A:
      state->matrix_index_a = value;
      break;
   case CP_MATINDEX_B:
      state->matrix_index_b = value;
      break;
   case CP_VCD_LO:
      state->vcd_lo = value;
      break;
   case CP_VCD_HI:
      state->vcd_hi = value;
      break;
   case CP_VAT_A:
      state->vat[index & CP_VAT_MASK].group0 = value;
      break;
   case CP_VAT_B:
      state->vat[index & CP_VAT_MASK].group1 = value;
      break;
   case CP_VAT_C:
      state->vat[index & CP_VAT_MASK].group2 = value;
      break;
   case CP_ARRAY_BASE:
      state->array_base[index] = value;
      break;
   case CP_ARRAY_STRIDE:
      state->array_stride[index] = value & 0xFF;
      break;
   default:
      /* Perf and metric groups (0x00, 0x10, 0x20) carry no fetch state. */
      break;
   }

   return true;
}

static
void
describe_position(const gx_cp_state *state, unsigned vat, gx_attribute *out)
{
   const uint32_t group0 = state->vat[vat].group0;

   out->source = (uint8_t)bits(state->vcd_lo, VCD_POS_SHIFT, 2);
   out->components = (uint8_t)(2 + bits(group0, VAT_POS_ELEMENTS, 1));
   out->component_format = (uint8_t)bits(group0, VAT_POS_FORMAT, 3);
   out->fraction = (uint8_t)bits(group0, VAT_POS_FRAC, 5);
}

static
void
describe_normal(const gx_cp_state *state, unsigned vat, gx_attribute *out)
{
   const uint32_t group0 = state->vat[vat].group0;

   out->source = (uint8_t)bits(state->vcd_lo, VCD_NRM_SHIFT, 2);
   out->components = bits(group0, VAT_NRM_ELEMENTS, 1) ? GX_ATTR_MAX_COMPONENTS : 1;
   out->component_format = (uint8_t)bits(group0, VAT_NRM_FORMAT, 3);
   /* Normals have no fraction field in the VAT: GX fixes it by format.
    * 8-bit normals carry 6 fractional bits, 16-bit ones 14. */
   if (out->component_format == GX_COMPONENT_S8) {
      out->fraction = 6;
   } else if (out->component_format == GX_COMPONENT_S16) {
      out->fraction = 14;
   }
}

static
void
describe_color(const gx_cp_state *state,
               unsigned vat,
               unsigned color_index,
               gx_attribute *out)
{
   const uint32_t group0 = state->vat[vat].group0;
   const unsigned shift = (color_index == 0) ? VCD_CLR0_SHIFT : VCD_CLR1_SHIFT;
   const unsigned elements = (color_index == 0) ? VAT_CLR0_ELEMENTS : VAT_CLR1_ELEMENTS;
   const unsigned format = (color_index == 0) ? VAT_CLR0_FORMAT : VAT_CLR1_FORMAT;

   out->source = (uint8_t)bits(state->vcd_lo, shift, 2);
   out->components = bits(group0, elements, 1) ? 4 : 3;
   out->color_format = (uint8_t)bits(group0, format, 3);
}

static
void
describe_texcoord(const gx_cp_state *state, unsigned vat, unsigned index, gx_attribute *out)
{
   const texcoord_layout *layout = &s_texcoord_layout[index];
   const gx_vat *table = &state->vat[vat];

   out->source =
      (uint8_t)bits(state->vcd_hi, VCD_TEXCOORD_SHIFT(index), 2);
   out->components =
      (uint8_t)(1 + bits(vat_group(table, layout->elements_group), layout->elements_shift, 1));
   out->component_format =
      (uint8_t)bits(vat_group(table, layout->format_group), layout->format_shift, 3);
   out->fraction =
      (uint8_t)bits(vat_group(table, layout->fraction_group), layout->fraction_shift, 5);
}

bool
gx_cp_attribute(const gx_cp_state *state,
                unsigned vat,
                gx_attr attribute,
                gx_attribute *out)
{
   if (state == NULL || out == NULL || vat >= GX_VAT_COUNT || attribute >= GX_ATTR_COUNT) {
      return false;
   }

   memset(out, 0, sizeof(*out));

   if (attribute <= GX_ATTR_TEX7MTXIDX) {
      /* Matrix indices are single bytes enabled by VCD_LO bits 0-8. */
      const uint32_t enable = state->vcd_lo & (1u << (unsigned)attribute);
      out->source = (enable != 0) ? GX_ATTR_DIRECT : GX_ATTR_NONE;
      out->components = 1;
      out->component_format = GX_COMPONENT_U8;
      return enable != 0;
   }

   switch (attribute) {
   case GX_ATTR_POS:
      describe_position(state, vat, out);
      break;
   case GX_ATTR_NRM:
      describe_normal(state, vat, out);
      break;
   case GX_ATTR_CLR0:
      describe_color(state, vat, 0, out);
      break;
   case GX_ATTR_CLR1:
      describe_color(state, vat, 1, out);
      break;
   default:
      describe_texcoord(state, vat, (unsigned)attribute - GX_ATTR_TEX0, out);
      break;
   }

   return out->source != GX_ATTR_NONE;
}

/* Whether a normal, tangent and binormal have an index each. The bit means
 * nothing for a normal alone. */
static
bool
three_indices(const gx_cp_state *state, unsigned vat, const gx_attribute *normal)
{
   return normal->components > 1 &&
          (state->vat[vat].group0 & (1u << VAT_NORMAL_INDEX3)) != 0;
}

/* Size in bytes of one attribute inside a vertex; 0 when the encoding is
 * undefined or the attribute is absent. `width` is the numbers in each of
 * its components. */
static
uint32_t
attribute_size(const gx_attribute *attribute, unsigned indices, unsigned width, bool is_color)
{
   switch (attribute->source) {
   case GX_ATTR_NONE:
      return 0;
   case GX_ATTR_INDEX8:
   case GX_ATTR_INDEX16:
      return (uint32_t)index_size(attribute->source) * indices;
   default:
      break;
   }

   if (is_color) {
      return color_size(attribute->color_format);
   }
   return (uint32_t)component_size(attribute->component_format) * attribute->components *
          width;
}

uint32_t
gx_cp_vertex_size(const gx_cp_state *state, unsigned vat)
{
   if (state == NULL || vat >= GX_VAT_COUNT) {
      return 0;
   }

   /* Matrix indices are always direct bytes. */
   uint32_t size = count_bits(state->vcd_lo & VCD_MTXIDX_ENABLE_MASK);
   bool valid = false;
   bool invalid = false;

   for (unsigned index = 0; index < GX_ATTR_COUNT - GX_ATTR_POS; index++) {
      const gx_attr attribute = (gx_attr)(GX_ATTR_POS + index);
      const bool is_color = (attribute == GX_ATTR_CLR0) || (attribute == GX_ATTR_CLR1);
      gx_attribute description;

      if (!gx_cp_attribute(state, vat, attribute, &description)) {
         continue;
      }

      /* A normal's components are whole vectors. */
      const bool is_normal = attribute == GX_ATTR_NRM;
      const unsigned indices = is_normal && three_indices(state, vat, &description) ? 3 : 1;
      const uint32_t bytes = attribute_size(&description, indices,
                                            is_normal ? GX_ATTR_MAX_COMPONENTS : 1, is_color);

      /* A present attribute with an undefined encoding (color formats 6 and 7)
       * cannot be decoded, so the whole VAT is unusable. */
      invalid = invalid || (bytes == 0);
      size += bytes;

      if (attribute == GX_ATTR_POS) {
         valid = true;
      }
   }

   /* Every vertex must carry a position. */
   return (valid && !invalid) ? size : 0;
}

/* Map a vertex attribute to its CP array, or -1 when it has none. */
static
int
array_index(gx_attr attribute)
{
   if (attribute < GX_ATTR_POS || attribute > GX_ATTR_TEX7) {
      return -1;
   }
   return (int)attribute - (int)GX_ATTR_POS;
}

uint32_t
gx_cp_array_base(const gx_cp_state *state, gx_attr attribute)
{
   const int array = array_index(attribute);
   if (state == NULL || array < 0) {
      return 0;
   }
   return state->array_base[array];
}

uint32_t
gx_cp_array_stride(const gx_cp_state *state, gx_attr attribute)
{
   const int array = array_index(attribute);
   if (state == NULL || array < 0) {
      return 0;
   }
   return state->array_stride[array];
}
