/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "gx/efb_textures.h"

#include <string.h>

enum { TF_RGB565 = 4, TF_RGB5A3 = 5, TF_RGBA8 = 6 };
enum { PF_Z24 = 3 };

/* Words of guest memory read to notice a change: spread over the image, few
 * enough to look at in every frame that samples it. */
#define SAMPLES 256u

/* A digest of the texels at an address; 0 if they are not readable. */
static uint32_t
digest(const gx_frame_builder *builder, uint32_t address, uint32_t width, uint32_t height,
       unsigned format)
{
   const uint32_t bytes = ((width + 3u) & ~3u) * ((height + 3u) & ~3u) *
                          (format == TF_RGBA8 ? 4u : 2u);
   const uint8_t *texels =
      builder->memory_read ? builder->memory_read(builder->memory_user, address, bytes) : NULL;
   if (!texels) {
      return 0;
   }
   uint32_t hash = 2166136261u;
   const uint32_t words = bytes / 4u;
   const uint32_t samples = words < SAMPLES ? words : SAMPLES;
   for (uint32_t i = 0; i < samples; i++) {
      uint32_t word;
      memcpy(&word, texels + (size_t) ((uint64_t) words * i / samples) * 4u, sizeof(word));
      hash = (hash ^ word) * 16777619u;
      hash ^= hash >> 15;
   }
   return hash;
}

bool
gx_efb_copy_supported(const gx_efb_copy *copy)
{
   const uint8_t format = gx_efb_copy_texture_format(copy);
   return !copy->to_xfb && !copy->half_scale && !copy->intensity_fmt &&
          copy->efb_format != PF_Z24 && format >= TF_RGB565 && format <= TF_RGBA8 &&
          copy->src_x + copy->width <= 640u && copy->src_y + copy->height <= 528u;
}

/* The slot for a copy to an address: the one it had, a free one, or the one
 * unused for longest. */
static uint32_t
slot_for(const gx_texture_cache *cache, uint32_t address)
{
   uint32_t best = 0;
   for (uint32_t i = 0; i < GX_EFB_TEXTURES; i++) {
      const gx_efb_texture *texture = &cache->efb[i];
      if (texture->used && texture->address == address) {
         return i;
      }
      const gx_efb_texture *chosen = &cache->efb[best];
      if (chosen->used && (!texture->used || texture->stamp < chosen->stamp)) {
         best = i;
      }
   }
   return best;
}

void
gx_efb_textures_take(gx_texture_cache *cache, const gx_frame *frame,
                     const gx_frame_builder *builder, uint8_t slots[GX_FRAME_MAX_COPIES])
{
   memset(slots, 0xFF, GX_FRAME_MAX_COPIES);
   for (uint32_t i = 0; i < frame->copy_count && i < GX_FRAME_MAX_COPIES; i++) {
      const gx_efb_copy *copy = &frame->copies[i];
      if (copy->to_xfb) {
         continue;
      }
      const uint32_t slot = slot_for(cache, copy->dest_address);
      gx_efb_texture *texture = &cache->efb[slot];
      if (!gx_efb_copy_supported(copy)) {
         /* Whatever was copied there before is overwritten all the same. */
         if (texture->used && texture->address == copy->dest_address) {
            texture->used = false;
         }
         continue;
      }
      gx_texture_cache_invalidate(cache, copy->dest_address);
      texture->address = copy->dest_address;
      texture->width = copy->width;
      texture->height = copy->height;
      texture->format = gx_efb_copy_texture_format(copy);
      texture->used = true;
      texture->stamp = ++cache->stamp;
      texture->contents = digest(builder, texture->address, texture->width, texture->height,
                                 texture->format);
      slots[i] = (uint8_t) slot;
   }
}

bool
gx_efb_textures_find(gx_texture_cache *cache, const gx_texture_map *map,
                     const gx_frame_builder *builder, uint32_t *slot)
{
   for (uint32_t i = 0; i < GX_EFB_TEXTURES; i++) {
      gx_efb_texture *texture = &cache->efb[i];
      if (!texture->used || texture->address != map->address || texture->width != map->width ||
          texture->height != map->height || texture->format != map->format) {
         continue;
      }
      if (digest(builder, texture->address, texture->width, texture->height,
                 texture->format) != texture->contents) {
         texture->used = false;
         return false;
      }
      texture->stamp = ++cache->stamp;
      *slot = i;
      return true;
   }
   return false;
}
