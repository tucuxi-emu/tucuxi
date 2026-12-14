/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Texture image identity and mip chains.
 */

#include "gx/texture_image.h"

#include <string.h>

bool
gx_texture_image_of(const gx_texture_map *map, gx_texture_image_key *out)
{
   if (!map || !out) {
      return false;
   }
   memset(out, 0, sizeof(*out));
   out->address = map->address;
   out->width = map->width;
   out->height = map->height;
   out->format = map->format;
   if (gx_texture_uses_tlut(map->format)) {
      out->tlut_offset = map->tlut_offset;
      out->tlut_format = map->tlut_format;
   }
   return true;
}

bool
gx_texture_image_of_equal(const gx_texture_image_key *a, const gx_texture_image_key *b)
{
   if (!a || !b) {
      return false;
   }
   return a->address == b->address && a->width == b->width && a->height == b->height &&
          a->format == b->format &&
          (!gx_texture_uses_tlut(a->format) ||
           (a->tlut_offset == b->tlut_offset && a->tlut_format == b->tlut_format));
}

unsigned
gx_texture_mip_chain(unsigned width, unsigned height, gx_texture_level *levels,
                     unsigned max_levels)
{
   if (width == 0 || height == 0 || width > GX_TEXTURE_MAX_SIDE ||
       height > GX_TEXTURE_MAX_SIDE || !levels || max_levels == 0) {
      return 0;
   }
   unsigned count = 0;
   unsigned w = width;
   unsigned h = height;
   for (;;) {
      if (count == GX_TEXTURE_MAX_LEVELS) {
         break;
      }
      if (count == max_levels) {
         /* Keep what was asked for, not less than level 0 alone. */
         return count;
      }
      levels[count].width = (uint16_t) w;
      levels[count].height = (uint16_t) h;
      count++;
      if (w == 1 && h == 1) {
         break;
      }
      w = (w + 1u) / 2u;
      h = (h + 1u) / 2u;
   }
   return count;
}

unsigned
gx_texture_image_lods(const gx_texture_map *map)
{
   if (!map) {
      return 1;
   }
   gx_texture_level levels[GX_TEXTURE_MAX_LEVELS];
   const unsigned chain =
      gx_texture_mip_chain(map->width, map->height, levels, GX_TEXTURE_MAX_LEVELS);
   if (chain <= 1) {
      return 1;
   }
   /* min_lod is fixed point 4.4: 0x10 is level 1.0, 0x08 level 0.5. A
    * range that starts at or above 1.0 never samples a coarser level. */
   if (map->min_lod >= 0x10u) {
      return 1;
   }
   return chain;
}
