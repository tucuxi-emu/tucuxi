/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief The palettes a frame's draws saw.
 */

#include "gx/palettes.h"

#include <stddef.h>
#include <string.h>

#include "gx/texture_image.h"

#define NOT_FOUND UINT32_MAX

void
gx_palettes_reset(gx_palettes *palettes)
{
   if (palettes) {
      palettes->half[0].count = palettes->half[0].used = 0;
      palettes->half[1].count = palettes->half[1].used = 0;
      palettes->current = 0;
   }
}

uint32_t
gx_palette_size(unsigned format)
{
   switch (format) {
   case GX_TEXFMT_C4:
      return 16u * 2u;
   case GX_TEXFMT_C8:
      return 256u * 2u;
   case GX_TEXFMT_C14X2:
      return 16384u * 2u;
   default:
      return 0;
   }
}

/* Its index in a half, or NOT_FOUND. */
static uint32_t
index_in(const gx_palettes *palettes, unsigned half, uint32_t name, uint32_t size)
{
   /* Most often one of the last. */
   for (uint32_t i = palettes->half[half].count; i-- > 0;) {
      if (palettes->half[half].names[i] == name && palettes->half[half].sizes[i] == size) {
         return i;
      }
   }
   return NOT_FOUND;
}

uint32_t
gx_palettes_keep(gx_palettes *palettes, const uint8_t *entries, uint32_t size)
{
   if (!palettes || !entries || size == 0 || size % 32u != 0 || size > GX_PALETTES_HALF) {
      return 0;
   }
   uint32_t name = gx_texture_digest(entries, size);
   if (name == 0) {
      name = 1; /* 0 is "none" */
   }
   /* One in the other half is kept again: that half is the next to go. */
   if (index_in(palettes, palettes->current, name, size) != NOT_FOUND) {
      return name;
   }
   if (palettes->half[palettes->current].count == GX_PALETTES_PER_HALF ||
       size > GX_PALETTES_HALF - palettes->half[palettes->current].used) {
      palettes->current ^= 1u;
      palettes->half[palettes->current].count = 0;
      palettes->half[palettes->current].used = 0;
   }
   const unsigned half = palettes->current;
   const uint32_t index = palettes->half[half].count++;
   palettes->half[half].names[index] = name;
   palettes->half[half].sizes[index] = size;
   palettes->half[half].offsets[index] = palettes->half[half].used;
   memcpy(palettes->half[half].bytes + palettes->half[half].used, entries, size);
   palettes->half[half].used += size;
   return name;
}

const uint8_t *
gx_palettes_find(const gx_palettes *palettes, uint32_t name, uint32_t size)
{
   if (!palettes || name == 0) {
      return NULL;
   }
   for (unsigned n = 0; n < 2; n++) {
      const unsigned half = palettes->current ^ n;
      const uint32_t index = index_in(palettes, half, name, size);
      if (index != NOT_FOUND) {
         return palettes->half[half].bytes + palettes->half[half].offsets[index];
      }
   }
   return NULL;
}
