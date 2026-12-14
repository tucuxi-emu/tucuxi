/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Texture coordinate generation in the XF shadow.
 *
 * Register values are encoded the way libogc's GX_SetTexCoordGen2 and
 * GX_LoadTexMtxImm write them (projection in bit 1, input form in bit 2,
 * texgen type in bits 4-6, source row in bits 7-11; post matrix index in
 * bits 0-5 and normalize in bit 8; GX_IDENTITY = 60, GX_DTTIDENTITY = 125,
 * i.e. post matrix 61), not from the decoder under test. */
#include "test.h"

#include <math.h>
#include <string.h>

#include "gx/xf_state.h"

static void
load_word(gx_xf_state *state, uint16_t address, uint32_t value)
{
   const uint8_t bytes[4] = {
      (uint8_t) (value >> 24), (uint8_t) (value >> 16), (uint8_t) (value >> 8),
      (uint8_t) value,
   };
   gx_xf_load(state, address, bytes, 1);
}

static void
load_floats(gx_xf_state *state, uint16_t address, const float *values, unsigned count)
{
   for (unsigned i = 0; i < count; i++) {
      uint32_t bits;
      memcpy(&bits, &values[i], sizeof(bits));
      load_word(state, (uint16_t) (address + i), bits);
   }
}

/* A 3x4 matrix at XF word `address`. */
static void
load_matrix(gx_xf_state *state, uint16_t address, const float m[12])
{
   load_floats(state, address, m, 12);
}

static const float s_identity[12] = {
   1, 0, 0, 0,
   0, 1, 0, 0,
   0, 0, 1, 0,
};

static bool
near(float a, float b)
{
   return fabsf(a - b) < 1e-5f;
}

/* GX_SetTexCoordGen(GX_TEXCOORDn, GX_TG_MTX2x4, GX_TG_TEXm, ...): ST
 * projection, AB11 input, regular, source row 5 + m. */
static uint32_t
texgen_2x4_from_tex(unsigned tex)
{
   return (5u + tex) << 7;
}

GX_TEST(xf_texgen_identity_2x4_passes_tex0_through)
{
   /* The gx_libogc_textured setup: GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY. */
   gx_xf_state state;
   gx_xf_reset(&state);
   load_matrix(&state, 60u * 4u, s_identity);
   load_word(&state, GX_XF_MATINDEX_A, 60u << 6);
   load_word(&state, GX_XF_NUM_TEXGENS, 1u);
   load_word(&state, GX_XF_TEXGEN0, texgen_2x4_from_tex(0));

   gx_vertex vertex;
   memset(&vertex, 0, sizeof(vertex));
   vertex.texcoords[0][0] = 0.5f;
   vertex.texcoords[0][1] = 0.25f;

   float out[3];
   GX_CHECK(gx_xf_texgen_count(&state) == 1u);
   GX_CHECK(gx_xf_texgen(&state, 0, &vertex, out) == GX_TEXGEN_OK);
   GX_CHECK(near(out[0], 0.5f));
   GX_CHECK(near(out[1], 0.25f));
   GX_CHECK(near(out[2], 1.0f));
}

GX_TEST(xf_texgen_2x4_applies_translation_and_ab11)
{
   /* s = 2s' + 0.5, t = t' * 3 - 1 from TEX1; AB11 makes the third input 1,
    * so a z column in the matrix still contributes. */
   gx_xf_state state;
   gx_xf_reset(&state);
   const float m[12] = {
      2, 0, 0.25f, 0.25f,
      0, 3, 0, -1,
      0, 0, 0, 0,
   };
   load_matrix(&state, 0u, m);
   load_word(&state, GX_XF_MATINDEX_A, 0u);
   load_word(&state, GX_XF_TEXGEN0 + 2u, texgen_2x4_from_tex(1));

   gx_vertex vertex;
   memset(&vertex, 0, sizeof(vertex));
   vertex.texcoords[1][0] = 1.0f;
   vertex.texcoords[1][1] = 2.0f;

   float out[3];
   GX_CHECK(gx_xf_texgen(&state, 2, &vertex, out) == GX_TEXGEN_OK);
   GX_CHECK(near(out[0], 2.0f + 0.25f + 0.25f));
   GX_CHECK(near(out[1], 5.0f));
   GX_CHECK(near(out[2], 1.0f));
}

GX_TEST(xf_texgen_3x4_from_position_uses_vertex_matrix_index)
{
   /* GX_TG_MTX3x4 from GX_TG_POS (projection STQ, ABC1, row 0), with the
    * vertex's own texture matrix index 3 overriding MATINDEX A (60). */
   gx_xf_state state;
   gx_xf_reset(&state);
   const float m[12] = {
      1, 0, 0, 1,
      0, 2, 0, 0,
      0, 0, 1, 4,
   };
   load_matrix(&state, 3u * 4u, m);
   load_matrix(&state, 60u * 4u, s_identity);
   load_word(&state, GX_XF_MATINDEX_A, 60u << 6);
   load_word(&state, GX_XF_TEXGEN0, (1u << 1) | (1u << 2));

   gx_vertex vertex;
   memset(&vertex, 0, sizeof(vertex));
   vertex.position[0] = 1.0f;
   vertex.position[1] = 2.0f;
   vertex.position[2] = 3.0f;
   vertex.present[GX_ATTR_TEX0MTXIDX] = true;
   vertex.matrix_index[1] = 3u;

   float out[3];
   GX_CHECK(gx_xf_texgen(&state, 0, &vertex, out) == GX_TEXGEN_OK);
   GX_CHECK(near(out[0], 2.0f));
   GX_CHECK(near(out[1], 4.0f));
   GX_CHECK(near(out[2], 7.0f));
}

GX_TEST(xf_texgen_reads_matindex_b_for_coordinates_4_to_7)
{
   gx_xf_state state;
   gx_xf_reset(&state);
   const float scale[12] = {
      10, 0, 0, 0,
      0, 10, 0, 0,
      0, 0, 1, 0,
   };
   load_matrix(&state, 9u * 4u, scale);
   /* MATINDEX B: texture 4 in bits 0-5, texture 5 in bits 6-11. */
   load_word(&state, GX_XF_MATINDEX_B, 9u << 6);
   load_word(&state, GX_XF_TEXGEN0 + 5u, texgen_2x4_from_tex(5));

   gx_vertex vertex;
   memset(&vertex, 0, sizeof(vertex));
   vertex.texcoords[5][0] = 0.5f;
   vertex.texcoords[5][1] = 0.25f;

   float out[3];
   GX_CHECK(gx_xf_texgen(&state, 5, &vertex, out) == GX_TEXGEN_OK);
   GX_CHECK(near(out[0], 5.0f));
   GX_CHECK(near(out[1], 2.5f));
}

GX_TEST(xf_texgen_dual_transform_normalizes_then_applies_post_matrix)
{
   /* Regular 3x4 from TEX0 with ABC1: (3, 4, 1) through a matrix whose third
    * row is zero gives (3, 4, 0). Dual texture transform with normalize and
    * post matrix 61 (GX_DTTIDENTITY slot) scaling by 2 and offsetting t. */
   gx_xf_state state;
   gx_xf_reset(&state);
   const float m[12] = {
      1, 0, 0, 0,
      0, 1, 0, 0,
      0, 0, 0, 0,
   };
   load_matrix(&state, 0u, m);
   const float post[12] = {
      2, 0, 0, 0,
      0, 2, 0, 1,
      0, 0, 1, 0,
   };
   load_matrix(&state, (uint16_t) (GX_XF_POST_MATRIX_BASE + 61u * 4u), post);
   load_word(&state, GX_XF_DUALTEX, 1u);
   load_word(&state, GX_XF_TEXGEN0, (1u << 1) | (1u << 2) | (5u << 7));
   load_word(&state, GX_XF_POST_TEXGEN0, 61u | (1u << 8));

   gx_vertex vertex;
   memset(&vertex, 0, sizeof(vertex));
   vertex.texcoords[0][0] = 3.0f;
   vertex.texcoords[0][1] = 4.0f;

   float out[3];
   GX_CHECK(gx_xf_texgen(&state, 0, &vertex, out) == GX_TEXGEN_OK);
   GX_CHECK(near(out[0], 1.2f));
   GX_CHECK(near(out[1], 2.6f));
   GX_CHECK(near(out[2], 0.0f));

   /* With dual transform off, the post matrix is ignored. */
   load_word(&state, GX_XF_DUALTEX, 0u);
   GX_CHECK(gx_xf_texgen(&state, 0, &vertex, out) == GX_TEXGEN_OK);
   GX_CHECK(near(out[0], 3.0f));
   GX_CHECK(near(out[1], 4.0f));
}

GX_TEST(xf_texgen_reports_emboss_and_colour_texgens_as_unsupported)
{
   gx_xf_state state;
   gx_xf_reset(&state);
   gx_vertex vertex;
   memset(&vertex, 0, sizeof(vertex));
   float out[3] = { 9.0f, 9.0f, 9.0f };

   /* GX_TG_BUMP0: type 1 (emboss). */
   load_word(&state, GX_XF_TEXGEN0, (1u << 4) | (5u << 7));
   GX_CHECK(gx_xf_texgen(&state, 0, &vertex, out) == GX_TEXGEN_UNSUPPORTED);
   GX_CHECK(out[0] == 0.0f && out[1] == 0.0f && out[2] == 1.0f);
   /* GX_TG_SRTG: type 2 (colour 0), source row 2. */
   load_word(&state, GX_XF_TEXGEN0, (2u << 4) | (2u << 7));
   GX_CHECK(gx_xf_texgen(&state, 0, &vertex, out) == GX_TEXGEN_UNSUPPORTED);

   GX_CHECK(gx_xf_texgen(&state, GX_XF_TEXGENS, &vertex, out) == GX_TEXGEN_INVALID);
   GX_CHECK(gx_xf_texgen(NULL, 0, &vertex, out) == GX_TEXGEN_INVALID);
   load_word(&state, GX_XF_NUM_TEXGENS, 15u);
   GX_CHECK(gx_xf_texgen_count(&state) == GX_XF_TEXGENS);
}
