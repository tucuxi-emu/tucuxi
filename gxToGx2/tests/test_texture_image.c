/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Texture identity and mip levels. */
#include "test.h"

#include <string.h>

#include "gx/texture_image.h"

static gx_texture_map
map(uint32_t address, unsigned width, unsigned height, unsigned format)
{
   gx_texture_map m;
   memset(&m, 0, sizeof(m));
   m.address = address;
   m.width = (uint16_t) width;
   m.height = (uint16_t) height;
   m.format = (uint8_t) format;
   m.min_lod = 0;
   m.max_lod = 0x10;
   return m;
}

GX_TEST(texture_image_key_ignores_the_sampler_but_not_the_palette)
{
   gx_texture_image_key a;
   gx_texture_image_key b;
   gx_texture_map one = map(0x9000u, 4, 4, 4);
   gx_texture_map two = one;
   GX_CHECK(gx_texture_image_of(&one, &a));
   GX_CHECK(gx_texture_image_of(&two, &b));
   GX_CHECK(gx_texture_image_of_equal(&a, &b));

   /* A different sampler is the same image. */
   two.wrap_s = 1;
   two.mag_filter = 1;
   two.min_filter = 1;
   two.max_lod = 0x20;
   GX_CHECK(gx_texture_image_of(&two, &b));
   GX_CHECK(gx_texture_image_of_equal(&a, &b));

   /* The same texels with smaller levels behind them are not. */
   two = map(0x9000u, 8, 8, 4);
   GX_CHECK(gx_texture_image_of(&two, &a));
   two.mip_filter = 1;
   GX_CHECK(gx_texture_image_of(&two, &b));
   GX_CHECK(!gx_texture_image_of_equal(&a, &b));

   /* A different palette is not either. */
   gx_texture_map c8 = map(0x9100u, 8, 4, 9);
   c8.tlut_offset = 0x40000u;
   c8.tlut_format = 2;
   GX_CHECK(gx_texture_image_of(&c8, &a));
   gx_texture_map other = c8;
   other.tlut_offset = 0x40200u;
   GX_CHECK(gx_texture_image_of(&other, &b));
   GX_CHECK(!gx_texture_image_of_equal(&a, &b));
   other = c8;
   other.tlut_format = 1;
   GX_CHECK(gx_texture_image_of(&other, &b));
   GX_CHECK(!gx_texture_image_of_equal(&a, &b));

   /* A known palette is the same one wherever it is in TMEM. */
   c8.palette = other.palette = 7;
   other.tlut_format = c8.tlut_format;
   other.tlut_offset = 0x40200u;
   GX_CHECK(gx_texture_image_of(&c8, &a));
   GX_CHECK(gx_texture_image_of(&other, &b));
   GX_CHECK(gx_texture_image_of_equal(&a, &b));
   other.palette = 8;
   GX_CHECK(gx_texture_image_of(&other, &b));
   GX_CHECK(!gx_texture_image_of_equal(&a, &b));

   /* A direct-colour image's stale palette fields are ignored. */
   gx_texture_map rgb565 = map(0x9200u, 4, 4, 4);
   rgb565.tlut_offset = 0x40000u;
   GX_CHECK(gx_texture_image_of(&rgb565, &a));
   rgb565.tlut_offset = 0;
   GX_CHECK(gx_texture_image_of(&rgb565, &b));
   GX_CHECK(gx_texture_image_of_equal(&a, &b));

   GX_CHECK(!gx_texture_image_of(NULL, &a));
   GX_CHECK(!gx_texture_image_of(&one, NULL));
}

GX_TEST(texture_image_levels_follow_the_filter_and_the_lod_range)
{
   gx_texture_map m = map(0x9000u, 32, 8, 4);
   m.max_lod = 0xA0; /* 10.0, as GX_InitTexObj() leaves it with mipmaps */
   GX_CHECK(gx_texture_image_levels(&m) == 1u); /* no mip filter */
   m.mip_filter = 1;
   GX_CHECK(gx_texture_image_levels(&m) == 6u); /* 32x8 down to 1x1 */
   m.max_lod = 0x20; /* 2.0 */
   GX_CHECK(gx_texture_image_levels(&m) == 3u);
   m.max_lod = 0x18; /* 1.5: between the second and the third */
   GX_CHECK(gx_texture_image_levels(&m) == 3u);
   m.max_lod = 0;
   GX_CHECK(gx_texture_image_levels(&m) == 1u);

   /* The largest has all 11; one with an odd size has none. */
   m = map(0x9000u, 1024, 1024, 4);
   m.max_lod = 0xA0;
   m.mip_filter = 2;
   GX_CHECK(gx_texture_image_levels(&m) == GX_TEXTURE_MAX_LEVELS);
   m.width = 640;
   GX_CHECK(gx_texture_image_levels(&m) == 1u);
   GX_CHECK(gx_texture_image_levels(NULL) == 1u);
}

GX_TEST(texture_image_sizes_count_every_level)
{
   gx_texture_map m = map(0x9000u, 8, 8, 4);
   GX_CHECK(gx_texture_image_size(&m) == 128u && gx_texture_image_rgba_size(&m) == 256u);
   m.mip_filter = 1;
   m.max_lod = 0xA0;
   /* 8x8, then 4x4, 2x2 and 1x1, which take a whole 4x4 block each. */
   GX_CHECK(gx_texture_image_size(&m) == 128u + 3u * 32u);
   GX_CHECK(gx_texture_image_rgba_size(&m) == (64u + 16u + 4u + 1u) * 4u);
}
