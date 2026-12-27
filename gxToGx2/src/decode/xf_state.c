/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief XF state shadow, position transform and texture coordinate generation.
 */

#include "gx/xf_state.h"

#include <math.h>
#include <string.h>

static uint32_t
read_be32(const uint8_t *bytes)
{
   return ((uint32_t) bytes[0] << 24) | ((uint32_t) bytes[1] << 16) |
          ((uint32_t) bytes[2] << 8) | (uint32_t) bytes[3];
}

static float
bits_to_float(uint32_t bits)
{
   float value;
   memcpy(&value, &bits, sizeof(value));
   return value;
}

void
gx_xf_reset(gx_xf_state *state)
{
   if (state) {
      memset(state, 0, sizeof(*state));
   }
}

void
gx_xf_load(gx_xf_state *state, uint16_t address, const uint8_t *values, unsigned count)
{
   if (!state || !values) {
      return;
   }
   for (unsigned i = 0; i < count; i++) {
      const uint32_t target = (uint32_t) address + i;
      const uint32_t word = read_be32(values + i * 4u);
      if (target < GX_XF_MATRIX_WORDS) {
         state->matrices[target] = word;
      } else if (target >= GX_XF_POST_MATRIX_BASE &&
                 target < GX_XF_POST_MATRIX_BASE + GX_XF_POST_MATRIX_WORDS) {
         state->post_matrices[target - GX_XF_POST_MATRIX_BASE] = word;
      } else if (target >= GX_XF_NORMAL_MATRIX_BASE &&
                 target < GX_XF_NORMAL_MATRIX_BASE + GX_XF_NORMAL_MATRIX_WORDS) {
         state->normal_matrices[target - GX_XF_NORMAL_MATRIX_BASE] = word;
      } else if (target >= GX_XF_LIGHT_BASE &&
                 target < GX_XF_LIGHT_BASE + GX_XF_LIGHT_WORDS) {
         state->lights[target - GX_XF_LIGHT_BASE] = word;
      } else if (target >= GX_XF_REGISTER_BASE &&
                 target < GX_XF_REGISTER_BASE + GX_XF_REGISTER_COUNT) {
         state->registers[target - GX_XF_REGISTER_BASE] = word;
         if (target >= GX_XF_PROJECTION && target <= GX_XF_PROJECTION_TYPE) {
            state->projection_loaded = true;
         } else if (target >= GX_XF_VIEWPORT && target < GX_XF_PROJECTION) {
            state->viewport_loaded = true;
         }
      }
   }
}

float
gx_xf_float(const gx_xf_state *state, uint32_t address)
{
   if (!state) {
      return 0.0f;
   }
   if (address < GX_XF_MATRIX_WORDS) {
      return bits_to_float(state->matrices[address]);
   }
   if (address >= GX_XF_POST_MATRIX_BASE &&
       address < GX_XF_POST_MATRIX_BASE + GX_XF_POST_MATRIX_WORDS) {
      return bits_to_float(state->post_matrices[address - GX_XF_POST_MATRIX_BASE]);
   }
   if (address >= GX_XF_REGISTER_BASE &&
       address < GX_XF_REGISTER_BASE + GX_XF_REGISTER_COUNT) {
      return bits_to_float(state->registers[address - GX_XF_REGISTER_BASE]);
   }
   return 0.0f;
}

void
gx_xf_view_position(const gx_xf_state *state, uint32_t matrix_index, const float position[3],
                    float view[3])
{
   /* Three rows of four words from matrix_index * 4. */
   const uint32_t base = (matrix_index & 0x3Fu) * 4u;
   if (base + 12u <= GX_XF_MATRIX_WORDS) {
      /* The usual case, without a range check per word. */
      float m[12];
      memcpy(m, &state->matrices[base], sizeof(m));
      for (unsigned row = 0; row < 3; row++) {
         const float *r = &m[row * 4u];
         view[row] = r[0] * position[0] + r[1] * position[1] + r[2] * position[2] + r[3];
      }
      return;
   }
   for (unsigned row = 0; row < 3; row++) {
      const uint32_t r = base + row * 4u;
      view[row] = gx_xf_float(state, r + 0) * position[0] +
                  gx_xf_float(state, r + 1) * position[1] +
                  gx_xf_float(state, r + 2) * position[2] + gx_xf_float(state, r + 3);
   }
}

void
gx_xf_view_normal(const gx_xf_state *state, uint32_t matrix_index, const float normal[3],
                  float view[3])
{
   /* Three rows of three words; the last indices run past the memory. */
   const uint32_t base = (matrix_index & 0x1Fu) * 3u;
   float m[9] = { 0 };
   const uint32_t left = GX_XF_NORMAL_MATRIX_WORDS - base;
   memcpy(m, &state->normal_matrices[base], (left < 9u ? left : 9u) * sizeof(m[0]));
   for (unsigned row = 0; row < 3; row++) {
      const float *r = &m[row * 3u];
      view[row] = r[0] * normal[0] + r[1] * normal[1] + r[2] * normal[2];
   }
   const float length = sqrtf(view[0] * view[0] + view[1] * view[1] + view[2] * view[2]);
   if (length > 0.0f) {
      for (unsigned i = 0; i < 3; i++) {
         view[i] /= length;
      }
   }
}

bool
gx_xf_transform_position(const gx_xf_state *state,
                         uint32_t matrix_index,
                         const float position[3],
                         float clip[4])
{
   if (!state || !position || !clip) {
      return false;
   }
   if (!state->projection_loaded) {
      clip[0] = position[0];
      clip[1] = position[1];
      clip[2] = position[2];
      clip[3] = 1.0f;
      return false;
   }

   float view[3];
   gx_xf_view_position(state, matrix_index, position, view);

   float p[6];
   for (unsigned i = 0; i < 6; i++) {
      p[i] = gx_xf_float(state, GX_XF_PROJECTION + i);
   }
   const bool orthographic =
      state->registers[GX_XF_PROJECTION_TYPE - GX_XF_REGISTER_BASE] != 0;

   float x, y, z, w;
   if (orthographic) {
      x = p[0] * view[0] + p[1];
      y = p[2] * view[1] + p[3];
      z = p[4] * view[2] + p[5];
      w = 1.0f;
   } else {
      x = p[0] * view[0] + p[1] * view[2];
      y = p[2] * view[1] + p[3] * view[2];
      z = p[4] * view[2] + p[5];
      w = -view[2];
   }

   /* Express the GX viewport relative to the EFB. Hardware maps NDC to EFB
    * pixels as origin + scale * ndc (origins carry a 342 bias, the y scale is
    * negative); as clip-space terms that is ndc' = a * ndc + b. */
   if (state->viewport_loaded) {
      const float sx = gx_xf_float(state, GX_XF_VIEWPORT + 0);
      const float sy = gx_xf_float(state, GX_XF_VIEWPORT + 1);
      const float ox = gx_xf_float(state, GX_XF_VIEWPORT + 3) - GX_XF_VIEWPORT_BIAS;
      const float oy = gx_xf_float(state, GX_XF_VIEWPORT + 4) - GX_XF_VIEWPORT_BIAS;
      const float half_w = GX_EFB_WIDTH * 0.5f;
      const float half_h = GX_EFB_HEIGHT * 0.5f;
      /* EFB pixel = o + s * ndc; EFB NDC = (pixel - half) / half, y down. */
      x = (sx / half_w) * x + ((ox - half_w) / half_w) * w;
      y = (-sy / half_h) * y - ((oy - half_h) / half_h) * w;
   }

   clip[0] = x;
   clip[1] = y;
   clip[2] = 2.0f * z + w; /* GX [-w, 0] -> GX2 [-w, w] */
   clip[3] = w;
   return true;
}

static uint32_t
xf_register(const gx_xf_state *state, uint32_t address)
{
   return state->registers[address - GX_XF_REGISTER_BASE];
}

unsigned
gx_xf_texgen_count(const gx_xf_state *state)
{
   if (!state) {
      return 0;
   }
   const unsigned count = xf_register(state, GX_XF_NUM_TEXGENS) & 0xFu;
   return count > GX_XF_TEXGENS ? GX_XF_TEXGENS : count;
}

/* TexMtxInfo (XF 0x1040 + n) fields. */
#define TEXGEN_PROJECTION_STQ(info) (((info) >> 1) & 1u)
#define TEXGEN_INPUT_ABC1(info) (((info) >> 2) & 1u)
#define TEXGEN_TYPE(info) (((info) >> 4) & 7u)
#define TEXGEN_SOURCE_ROW(info) (((info) >> 7) & 0x1Fu)
/* PostMtxInfo (XF 0x1050 + n) fields. */
#define POST_INDEX(info) ((info) & 0x3Fu)
#define POST_NORMALIZE(info) (((info) >> 8) & 1u)

enum {
   TEXGEN_REGULAR = 0,
   SOURCE_GEOMETRY = 0,
   SOURCE_NORMAL = 1,
   SOURCE_BINORMAL_T = 3,
   SOURCE_BINORMAL_B = 4,
   SOURCE_TEX0 = 5,
   SOURCE_TEX7 = 12
};

/* The texture matrix row index for coordinate `texgen`: the vertex's own
 * index when it carries one, otherwise MATINDEX A (texture 0-3, 6-bit fields
 * from bit 6) or MATINDEX B (texture 4-7, from bit 0). */
static uint32_t
texture_matrix_index(const gx_xf_state *state, unsigned texgen, const gx_vertex *vertex)
{
   if (vertex->present[GX_ATTR_TEX0MTXIDX + texgen]) {
      return vertex->matrix_index[1u + texgen] & 0x3Fu;
   }
   if (texgen < 4u) {
      return (xf_register(state, GX_XF_MATINDEX_A) >> (6u + 6u * texgen)) & 0x3Fu;
   }
   return (xf_register(state, GX_XF_MATINDEX_B) >> (6u * (texgen - 4u))) & 0x3Fu;
}

/* Rows `rows` of the 3x4 matrix at XF word `base` times (x, y, z, 1). */
static void
multiply_rows(const gx_xf_state *state, uint32_t base, unsigned rows, const float in[3],
              float out[3])
{
   for (unsigned row = 0; row < rows; row++) {
      const uint32_t r = base + row * 4u;
      out[row] = gx_xf_float(state, r + 0) * in[0] + gx_xf_float(state, r + 1) * in[1] +
                 gx_xf_float(state, r + 2) * in[2] + gx_xf_float(state, r + 3);
   }
}

gx_texgen_status
gx_xf_texgen(const gx_xf_state *state, unsigned texgen, const gx_vertex *vertex, float out[3])
{
   if (!state || !vertex || !out || texgen >= GX_XF_TEXGENS) {
      return GX_TEXGEN_INVALID;
   }
   out[0] = 0.0f;
   out[1] = 0.0f;
   out[2] = 1.0f;

   const uint32_t info = xf_register(state, GX_XF_TEXGEN0 + texgen);
   const uint32_t row = TEXGEN_SOURCE_ROW(info);
   if (TEXGEN_TYPE(info) != TEXGEN_REGULAR) {
      return GX_TEXGEN_UNSUPPORTED;
   }

   float source[3];
   if (row == SOURCE_GEOMETRY) {
      memcpy(source, vertex->position, sizeof(source));
   } else if (row == SOURCE_NORMAL) {
      memcpy(source, vertex->normals[0], sizeof(source));
   } else if (row == SOURCE_BINORMAL_T) {
      memcpy(source, vertex->normals[1], sizeof(source));
   } else if (row == SOURCE_BINORMAL_B) {
      memcpy(source, vertex->normals[2], sizeof(source));
   } else if (row >= SOURCE_TEX0 && row <= SOURCE_TEX7) {
      source[0] = vertex->texcoords[row - SOURCE_TEX0][0];
      source[1] = vertex->texcoords[row - SOURCE_TEX0][1];
      source[2] = 1.0f;
   } else {
      return GX_TEXGEN_UNSUPPORTED; /* colours feed colour texgens only */
   }
   if (!TEXGEN_INPUT_ABC1(info)) {
      source[2] = 1.0f;
   }

   const uint32_t matrix = texture_matrix_index(state, texgen, vertex) * 4u;
   float coord[3] = { 0.0f, 0.0f, 1.0f };
   multiply_rows(state, matrix, TEXGEN_PROJECTION_STQ(info) ? 3u : 2u, source, coord);

   if (xf_register(state, GX_XF_DUALTEX) & 1u) {
      const uint32_t post = xf_register(state, GX_XF_POST_TEXGEN0 + texgen);
      if (POST_NORMALIZE(post)) {
         const float length =
            sqrtf(coord[0] * coord[0] + coord[1] * coord[1] + coord[2] * coord[2]);
         if (length > 0.0f) {
            for (unsigned i = 0; i < 3; i++) {
               coord[i] /= length;
            }
         }
      }
      const float in[3] = { coord[0], coord[1], coord[2] };
      multiply_rows(state, GX_XF_POST_MATRIX_BASE + POST_INDEX(post) * 4u, 3u, in, coord);
   }

   memcpy(out, coord, sizeof(coord));
   return GX_TEXGEN_OK;
}
