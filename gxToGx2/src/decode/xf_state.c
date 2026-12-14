/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief XF state shadow and position transform.
 */

#include "gx/xf_state.h"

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
   if (address >= GX_XF_REGISTER_BASE &&
       address < GX_XF_REGISTER_BASE + GX_XF_REGISTER_COUNT) {
      return bits_to_float(state->registers[address - GX_XF_REGISTER_BASE]);
   }
   return 0.0f;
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

   /* Position matrix: three rows of four words from matrix_index * 4. */
   const uint32_t base = (matrix_index & 0x3Fu) * 4u;
   float view[3];
   for (unsigned row = 0; row < 3; row++) {
      const uint32_t r = base + row * 4u;
      view[row] = gx_xf_float(state, r + 0) * position[0] +
                  gx_xf_float(state, r + 1) * position[1] +
                  gx_xf_float(state, r + 2) * position[2] +
                  gx_xf_float(state, r + 3);
   }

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
