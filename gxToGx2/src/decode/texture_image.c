/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Texture image identity and mip levels.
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
   out->levels = (uint8_t) gx_texture_image_levels(map);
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
          a->format == b->format && a->levels == b->levels &&
          (!gx_texture_uses_tlut(a->format) ||
           (a->tlut_offset == b->tlut_offset && a->tlut_format == b->tlut_format));
}

static bool
power_of_two(unsigned value)
{
   return value != 0 && (value & (value - 1u)) == 0;
}

unsigned
gx_texture_image_levels(const gx_texture_map *map)
{
   if (!map || map->mip_filter == 0 || !power_of_two(map->width) || !power_of_two(map->height)) {
      return 1;
   }
   /* max_lod is fixed point 4.4; a part of a level needs the next one too. */
   const unsigned wanted = (map->max_lod + 15u) / 16u + 1u;
   unsigned levels = 1;
   for (unsigned side = map->width > map->height ? map->width : map->height; side > 1u;
        side >>= 1) {
      levels++;
   }
   return wanted < levels ? wanted : levels;
}

uint32_t
gx_texture_image_size(const gx_texture_map *map)
{
   /* Where a level behind the last would start. */
   return map ? gx_texture_level_offset(map->format, map->width, map->height,
                                        gx_texture_image_levels(map))
              : 0;
}

size_t
gx_texture_image_rgba_size(const gx_texture_map *map)
{
   size_t size = 0;
   const unsigned levels = gx_texture_image_levels(map);
   for (unsigned level = 0; level < levels; level++) {
      unsigned width, height;
      if (!map || !gx_texture_level_size(map->width, map->height, level, &width, &height)) {
         return 0;
      }
      size += (size_t) width * height * 4u;
   }
   return size;
}
