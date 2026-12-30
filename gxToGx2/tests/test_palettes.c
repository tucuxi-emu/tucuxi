/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Keeping the palettes a frame's draws saw. */
#include "test.h"

#include <string.h>

#include "gx/palettes.h"

static gx_palettes s_palettes;

static const uint8_t *
palette(unsigned number)
{
   static uint8_t entries[512];
   memset(entries, 0, sizeof(entries));
   entries[0] = (uint8_t) (number >> 8);
   entries[1] = (uint8_t) number;
   return entries;
}

GX_TEST(palettes_are_named_by_their_colours)
{
   gx_palettes_reset(&s_palettes);
   const uint32_t one = gx_palettes_keep(&s_palettes, palette(1), 512);
   const uint32_t two = gx_palettes_keep(&s_palettes, palette(2), 512);
   GX_CHECK(one != 0u && two != 0u && one != two);
   GX_CHECK(gx_palettes_keep(&s_palettes, palette(1), 512) == one);
   GX_CHECK(s_palettes.half[0].count == 2u);
   const uint8_t *found = gx_palettes_find(&s_palettes, one, 512);
   GX_CHECK(found && memcmp(found, palette(1), 512) == 0);
   GX_CHECK(gx_palettes_find(&s_palettes, one, 32) == NULL);
   GX_CHECK(gx_palettes_find(&s_palettes, 0, 512) == NULL);

   GX_CHECK(gx_palettes_keep(NULL, palette(1), 512) == 0u);
   GX_CHECK(gx_palettes_keep(&s_palettes, NULL, 512) == 0u);
   GX_CHECK(gx_palettes_keep(&s_palettes, palette(1), 40) == 0u);
   GX_CHECK(gx_palettes_keep(&s_palettes, palette(1), GX_PALETTES_HALF + 32u) == 0u);
   GX_CHECK(gx_palette_size(GX_TEXFMT_C4) == 32u && gx_palette_size(GX_TEXFMT_C8) == 512u);
   GX_CHECK(gx_palette_size(GX_TEXFMT_C14X2) == 32768u && gx_palette_size(GX_TEXFMT_I4) == 0u);
}

GX_TEST(palettes_in_use_outlive_those_that_are_not)
{
   gx_palettes_reset(&s_palettes);
   const uint32_t unused = gx_palettes_keep(&s_palettes, palette(1000), 512);
   const uint32_t used = gx_palettes_keep(&s_palettes, palette(2000), 512);
   for (unsigned i = 0; i < 900; i++) {
      gx_palettes_keep(&s_palettes, palette(i), 512);
      GX_CHECK(gx_palettes_find(&s_palettes, used, 512) != NULL);
      if (i % 200u == 0) {
         GX_CHECK(gx_palettes_keep(&s_palettes, palette(2000), 512) == used);
      }
   }
   GX_CHECK(gx_palettes_find(&s_palettes, unused, 512) == NULL);
}
