/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "gx/efb_textures.h"

#include <string.h>

#include "gx/texture.h"

enum { TF_I4 = 0, TF_I8 = 1, TF_IA4 = 2, TF_IA8 = 3, TF_RGB565 = 4, TF_RGB5A3 = 5, TF_RGBA8 = 6 };

/* Words of guest memory read to notice a change: spread over the image, few
 * enough to look at in every frame that samples it. */
#define SAMPLES 256u

/* A digest of the texels at an address; 0 if they are not readable. */
static uint32_t
digest(const gx_frame_builder *builder, uint32_t address, uint32_t width, uint32_t height,
       unsigned format)
{
   const uint32_t bytes = (uint32_t) gx_texture_size(format, width, height);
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

/* The texture format a program samples a copy as, by copy format. */
static const uint8_t k_sampled[13] = {
   [0x0] = TF_I4,     [0x1] = TF_I8,     [0x2] = TF_IA4,   [0x3] = TF_IA8,
   [0x4] = TF_RGB565, [0x5] = TF_RGB5A3, [0x6] = TF_RGBA8, [0x7] = TF_I8,
   [0x8] = TF_I8,     [0x9] = TF_I8,     [0xA] = TF_I8,    [0xB] = TF_IA8,
   [0xC] = TF_IA8,
};

bool
gx_efb_copy_supported(const gx_efb_copy *copy)
{
   return !copy->to_xfb && gx_efb_copy_texture_format(copy) < sizeof(k_sampled) &&
          copy->src_x < GX_BP_EFB_WIDTH && copy->src_y < GX_BP_EFB_HEIGHT;
}

bool
gx_efb_copy_is_depth(const gx_efb_copy *copy)
{
   return copy->efb_format == GX_EFB_Z24;
}

bool
gx_efb_copy_converts(const gx_efb_copy *copy)
{
   const uint8_t format = gx_efb_copy_texture_format(copy);
   const bool past_edge = copy->src_x + copy->width > GX_BP_EFB_WIDTH ||
                          copy->src_y + copy->height > GX_BP_EFB_HEIGHT;
   return copy->half_scale || past_edge || gx_efb_copy_is_depth(copy) ||
          (copy->intensity_fmt && copy->auto_conv) || format < TF_RGB565 || format > TF_RGBA8;
}

void
gx_efb_copy_image(const gx_efb_copy *copy, gx_efb_image *out)
{
   const uint8_t format = gx_efb_copy_texture_format(copy);
   const unsigned shift = copy->half_scale ? 1u : 0u;
   const uint32_t width = (uint32_t) copy->width >> shift;
   const uint32_t height = (uint32_t) copy->height >> shift;
   out->width = (uint16_t) (width ? width : 1u);
   out->height = (uint16_t) (height ? height : 1u);
   out->format = format < sizeof(k_sampled) ? k_sampled[format] : (uint8_t) TF_RGBA8;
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
      gx_efb_image image;
      gx_efb_copy_image(copy, &image);
      texture->width = image.width;
      texture->height = image.height;
      texture->format = image.format;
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
