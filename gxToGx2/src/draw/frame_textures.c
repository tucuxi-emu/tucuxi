/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Decoding a frame's textures for a renderer on another thread.
 */

#include "gx/frame_textures.h"

#include <string.h>

/* Same image: address, size, format and palette (not the sampler). */
static bool
same_image(const gx_texture_map *a, const gx_texture_map *b)
{
   return a->address == b->address && a->width == b->width && a->height == b->height &&
          a->format == b->format &&
          (!gx_texture_uses_tlut(a->format) ||
           (a->tlut_offset == b->tlut_offset && a->tlut_format == b->tlut_format));
}

/* The index of a map's image, decoding it on first use. */
static uint8_t
texture_for(gx_frame_textures *out, const gx_texture_map *map, const gx_frame_builder *builder,
            uint8_t *pool, size_t pool_size)
{
   for (uint32_t i = 0; i < out->count; i++) {
      if (same_image(&out->textures[i].map, map)) {
         return (uint8_t) i;
      }
   }
   if (out->count == GX_FRAME_MAX_TEXTURES) {
      out->dropped++;
      return GX_FRAME_NO_TEXTURE;
   }

   gx_frame_texture *texture = &out->textures[out->count];
   memset(texture, 0, sizeof(*texture));
   texture->map = *map;
   const size_t bytes = (size_t) map->width * map->height * 4u;
   /* Keep each image 4-byte aligned in the pool (it already is: RGBA8). */
   if (bytes != 0 && bytes <= pool_size - out->pool_used) {
      texture->offset = (uint32_t) out->pool_used;
      if (gx_frame_builder_decode_texture(builder, map, pool + out->pool_used, bytes)) {
         texture->decoded = true;
         out->pool_used += bytes;
      }
   }
   if (!texture->decoded) {
      out->failed++;
   }
   return (uint8_t) out->count++;
}

bool
gx_frame_textures_build(gx_frame_textures *out, const gx_frame *frame,
                        const gx_frame_builder *builder, uint8_t *pool, size_t pool_size)
{
   if (!out || !frame || !builder || (!pool && pool_size != 0)) {
      return false;
   }
   out->count = 0;
   out->pool = pool;
   out->pool_used = 0;
   out->failed = 0;
   out->dropped = 0;
   const uint32_t states =
      frame->state_count > GX_FRAME_MAX_STATES ? GX_FRAME_MAX_STATES : frame->state_count;
   memset(out->index, GX_FRAME_NO_TEXTURE, (size_t) states * sizeof(out->index[0]));
   for (uint32_t s = 0; s < states; s++) {
      const gx_draw_state *state = &frame->states[s];
      for (unsigned m = 0; m < GX_TEXMAPS; m++) {
         if (state->texmaps & (1u << m)) {
            out->index[s][m] = texture_for(out, &state->maps[m], builder, pool, pool_size);
         }
      }
   }
   return true;
}

const uint8_t *
gx_frame_texture_texels(const gx_frame_textures *textures, const gx_frame_texture *texture)
{
   if (!textures || !texture || !texture->decoded || !textures->pool) {
      return NULL;
   }
   return textures->pool + texture->offset;
}
