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
      /* Which palette it is, if that is known, and not where. */
      out->palette = map->palette;
      out->tlut_offset = map->palette ? 0 : map->tlut_offset;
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
           (a->tlut_offset == b->tlut_offset && a->palette == b->palette &&
            a->tlut_format == b->tlut_format));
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

/* One step of the digest. For a given sum every word gives another result. */
static inline uint32_t
digest_word(uint32_t sum, uint32_t word)
{
   sum = (sum ^ word) * 16777619u;
   return sum << 13 | sum >> 19;
}

uint32_t
gx_texture_digest(const uint8_t *texels, uint32_t size)
{
   /* Texels come in blocks of 32 bytes, a cache line. A frame may sample
    * megabytes, most of the time spent waiting for memory: ask for the lines
    * ahead, and keep four sums so that none waits for the one before. */
   uint32_t sum[4] = { 2166136261u, 0x9E3779B1u, 0x85EBCA77u, 0xC2B2AE3Du };
   for (uint32_t i = 0; i + 32u <= size; i += 32u) {
      uint32_t words[8];
      __builtin_prefetch(texels + i + 128u);
      memcpy(words, texels + i, sizeof(words));
      for (unsigned n = 0; n < 4; n++) {
         sum[n] = digest_word(digest_word(sum[n], words[n]), words[n + 4u]);
      }
   }
   return digest_word(digest_word(digest_word(sum[0], sum[1]), sum[2]), sum[3]);
}
