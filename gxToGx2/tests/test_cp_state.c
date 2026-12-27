/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stddef.h>

#include "gx/cp_state.h"

static
gx_cp_state
triangle_state(void)
{
   gx_cp_state state;

   gx_cp_reset(&state);
   /* Position direct, float, xyz. */
   state.vcd_lo = 1u << 9;
   state.vat[0].group0 = (4u << 1) | 1u;
   return state;
}

GX_TEST(cp_vertex_size_requires_position)
{
   gx_cp_state state;

   gx_cp_reset(&state);
   GX_CHECK(gx_cp_vertex_size(&state, 0) == 0);

   state = triangle_state();
   GX_CHECK(gx_cp_vertex_size(&state, 0) == 12);
}

GX_TEST(cp_vertex_size_rejects_bad_arguments)
{
   gx_cp_state state = triangle_state();

   GX_CHECK(gx_cp_vertex_size(&state, GX_VAT_COUNT) == 0);
   GX_CHECK(gx_cp_vertex_size(NULL, 0) == 0);
}

GX_TEST(cp_vertex_size_fixed_point_xy)
{
   gx_cp_state state = triangle_state();

   /* Two s16 components with a fixed-point shift still occupy four bytes. */
   state.vat[0].group0 = (3u << 1) | (5u << 4);
   GX_CHECK(gx_cp_vertex_size(&state, 0) == 4);

   gx_attribute attribute;
   GX_CHECK(gx_cp_attribute(&state, 0, GX_ATTR_POS, &attribute));
   GX_CHECK(attribute.components == 2);
   GX_CHECK(attribute.component_format == GX_COMPONENT_S16);
   GX_CHECK(attribute.fraction == 5);
   GX_CHECK(attribute.source == GX_ATTR_DIRECT);
}

GX_TEST(cp_vertex_size_counts_matrix_indices)
{
   gx_cp_state state = triangle_state();

   state.vcd_lo |= (1u << 0) | (1u << 4);
   GX_CHECK(gx_cp_vertex_size(&state, 0) == 14);

   gx_attribute attribute;
   GX_CHECK(gx_cp_attribute(&state, 0, GX_ATTR_POSMTXIDX, &attribute));
   GX_CHECK(attribute.components == 1);
   GX_CHECK(attribute.component_format == GX_COMPONENT_U8);
   GX_CHECK(gx_cp_attribute(&state, 0, GX_ATTR_TEX3MTXIDX, &attribute));
   GX_CHECK(!gx_cp_attribute(&state, 0, GX_ATTR_TEX0MTXIDX, &attribute));
   GX_CHECK(attribute.source == GX_ATTR_NONE);
}

GX_TEST(cp_vertex_size_colors)
{
   gx_cp_state state = triangle_state();

   /* Color 0 direct, RGBA8888, four components. */
   state.vcd_lo |= 1u << 13;
   state.vat[0].group0 |= (5u << 14) | (1u << 13);
   GX_CHECK(gx_cp_vertex_size(&state, 0) == 16);

   gx_attribute attribute;
   GX_CHECK(gx_cp_attribute(&state, 0, GX_ATTR_CLR0, &attribute));
   GX_CHECK(attribute.components == 4);
   GX_CHECK(attribute.color_format == GX_COLOR_RGBA8888);

   /* Undefined color encodings make the VAT unusable. */
   state.vat[0].group0 = (state.vat[0].group0 & ~(7u << 14)) | (6u << 14);
   GX_CHECK(gx_cp_vertex_size(&state, 0) == 0);
}

GX_TEST(cp_vertex_size_indexed_normal)
{
   gx_cp_state state = triangle_state();

   /* Normal as a 16-bit index. */
   state.vcd_lo |= 3u << 11;
   GX_CHECK(gx_cp_vertex_size(&state, 0) == 14);

   /* NormalIndex3 means nothing for a single normal; with a tangent and a
    * binormal there are three indices. */
   state.vat[0].group0 |= 1u << 31;
   GX_CHECK(gx_cp_vertex_size(&state, 0) == 14);
   state.vat[0].group0 |= 1u << 9;
   GX_CHECK(gx_cp_vertex_size(&state, 0) == 18);

   /* A direct normal/binormal/tangent triple in s8. */
   state.vat[0].group0 = (state.vat[0].group0 & ~(3u << 11)) | (1u << 9) | (1u << 10);
   state.vcd_lo = (state.vcd_lo & ~(3u << 11)) | (1u << 11);
   GX_CHECK(gx_cp_vertex_size(&state, 0) == 21);
}

GX_TEST(cp_vertex_size_direct_normal_is_a_vector)
{
   /* 12 bytes of position and colour, then x, y, z. */
   static const struct
   {
      uint32_t format, size;
   } cases[] = { { 1, 3 }, { 3, 6 }, { 4, 12 } };
   for (unsigned i = 0; i < 3; i++) {
      gx_cp_state state = triangle_state();
      state.vcd_lo |= 1u << 11;
      state.vat[0].group0 |= cases[i].format << 10;
      GX_CHECK(gx_cp_vertex_size(&state, 0) == 12 + cases[i].size);
      state.vat[0].group0 |= 1u << 9; /* and tangent and binormal */
      GX_CHECK(gx_cp_vertex_size(&state, 0) == 12 + 3 * cases[i].size);
   }
}

GX_TEST(cp_vertex_size_texcoords)
{
   gx_cp_state state = triangle_state();
   gx_attribute attribute;

   /* Texcoord 3 direct, s16, st. */
   state.vcd_hi = 1u << 6;
   state.vat[0].group1 |= (1u << 18) | (3u << 19);
   GX_CHECK(gx_cp_vertex_size(&state, 0) == 16);
   GX_CHECK(gx_cp_attribute(&state, 0, GX_ATTR_TEX3, &attribute));
   GX_CHECK(attribute.components == 2);
   GX_CHECK(attribute.component_format == GX_COMPONENT_S16);

   /* Texcoord 7: elements/format in VAT C, fraction in the low bits. */
   state.vcd_hi |= 1u << 14;
   state.vat[0].group2 |= (1u << 23) | (4u << 24) | (7u << 27);
   GX_CHECK(gx_cp_vertex_size(&state, 0) == 24);
   GX_CHECK(gx_cp_attribute(&state, 0, GX_ATTR_TEX7, &attribute));
   GX_CHECK(attribute.component_format == GX_COMPONENT_F32);
   GX_CHECK(attribute.fraction == 7);

   GX_CHECK(!gx_cp_attribute(&state, 0, GX_ATTR_TEX0, &attribute));
   GX_CHECK(attribute.source == GX_ATTR_NONE);
}

GX_TEST(cp_vertex_size_is_per_vat)
{
   gx_cp_state state = triangle_state();

   /* Descriptors are shared, so VAT 1 also has a position; its default VAT
    * encodes it as two u8 components. */
   GX_CHECK(gx_cp_vertex_size(&state, 1) == 2);

   /* Only VAT 1 gets the undefined color format. */
   state.vcd_lo |= 1u << 13;
   state.vat[1].group0 |= 6u << 14;
   GX_CHECK(gx_cp_vertex_size(&state, 1) == 0);
   GX_CHECK(gx_cp_vertex_size(&state, 0) == 14);
}

GX_TEST(cp_load_updates_shadow)
{
   gx_cp_state state;

   gx_cp_reset(&state);
   GX_CHECK(gx_cp_load(&state, 0x50, 0x1234));
   GX_CHECK(state.vcd_lo == 0x1234);
   GX_CHECK(gx_cp_load(&state, 0x60, 0x5678));
   GX_CHECK(state.vcd_hi == 0x5678);
   GX_CHECK(gx_cp_load(&state, 0x30, 7));
   GX_CHECK(state.matrix_index_a == 7);
   GX_CHECK(gx_cp_load(&state, 0x40, 8));
   GX_CHECK(state.matrix_index_b == 8);
   GX_CHECK(!gx_cp_load(NULL, 0x50, 0));

   /* VAT index is the low three bits; group A starts at 0x70. */
   GX_CHECK(gx_cp_load(&state, 0x71, 0xA0));
   GX_CHECK(state.vat[1].group0 == 0xA0);
   GX_CHECK(gx_cp_load(&state, 0x82, 0xB0));
   GX_CHECK(state.vat[2].group1 == 0xB0);
   GX_CHECK(gx_cp_load(&state, 0x97, 0xC0));
   GX_CHECK(state.vat[7].group2 == 0xC0);

   GX_CHECK(gx_cp_load(&state, 0xA4, 0x80001234));
   GX_CHECK(state.array_base[4] == 0x80001234);
   GX_CHECK(gx_cp_load(&state, 0xB4, 0x1FF));
   GX_CHECK(state.array_stride[4] == 0xFF);

   /* Unknown perf groups carry no state and are still accepted. */
   GX_CHECK(gx_cp_load(&state, 0x20, 0));
}

GX_TEST(cp_array_lookup)
{
   gx_cp_state state = triangle_state();

   state.array_base[0] = 0x1000;
   state.array_stride[0] = 12;
   state.array_base[4] = 0x2000;

   GX_CHECK(gx_cp_array_base(&state, GX_ATTR_POS) == 0x1000);
   GX_CHECK(gx_cp_array_stride(&state, GX_ATTR_POS) == 12);
   GX_CHECK(gx_cp_array_base(&state, GX_ATTR_TEX0) == 0x2000);
   GX_CHECK(gx_cp_array_base(&state, GX_ATTR_TEX7) == 0);
   GX_CHECK(gx_cp_array_base(&state, GX_ATTR_POSMTXIDX) == 0);
   GX_CHECK(gx_cp_array_base(NULL, GX_ATTR_POS) == 0);
}

GX_TEST(cp_attribute_rejects_bad_arguments)
{
   gx_cp_state state = triangle_state();
   gx_attribute attribute;

   GX_CHECK(!gx_cp_attribute(&state, GX_VAT_COUNT, GX_ATTR_POS, &attribute));
   GX_CHECK(!gx_cp_attribute(&state, 0, GX_ATTR_COUNT, &attribute));
   GX_CHECK(!gx_cp_attribute(&state, 0, GX_ATTR_POS, NULL));
   GX_CHECK(!gx_cp_attribute(NULL, 0, GX_ATTR_POS, &attribute));
}
