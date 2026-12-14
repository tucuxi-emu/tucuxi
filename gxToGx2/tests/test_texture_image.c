/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Texture identity and mip chains. */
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
   two.min_filter = 5;
   two.max_lod = 0x20;
   GX_CHECK(gx_texture_image_of(&two, &b));
   GX_CHECK(gx_texture_image_of_equal(&a, &b));

   /* A different palette is not. */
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

GX_TEST(texture_mip_chain_halves_to_one_texel)
{
   gx_texture_level levels[GX_TEXTURE_MAX_LEVELS];
   unsigned count = gx_texture_mip_chain(8, 8, levels, GX_TEXTURE_MAX_LEVELS);
   GX_CHECK(count == 4u);
   GX_CHECK(levels[0].width == 8 && levels[0].height == 8);
   GX_CHECK(levels[1].width == 4);
   GX_CHECK(levels[2].width == 2);
   GX_CHECK(levels[3].width == 1 && levels[3].height == 1);

   /* The largest texture stops at 11 levels. */
   count = gx_texture_mip_chain(1024, 1024, levels, GX_TEXTURE_MAX_LEVELS);
   GX_CHECK(count == GX_TEXTURE_MAX_LEVELS);
   GX_CHECK(levels[10].width == 1 && levels[10].height == 1);

   /* Non-square and odd sizes round down, never below one texel. */
   count = gx_texture_mip_chain(8, 4, levels, GX_TEXTURE_MAX_LEVELS);
   GX_CHECK(count == 4u);
   GX_CHECK(levels[1].width == 4 && levels[1].height == 2);
   GX_CHECK(levels[2].width == 2 && levels[2].height == 1);
   GX_CHECK(levels[3].width == 1 && levels[3].height == 1);
   count = gx_texture_mip_chain(5, 3, levels, GX_TEXTURE_MAX_LEVELS);
   GX_CHECK(count == 4u);
   GX_CHECK(levels[1].width == 3 && levels[1].height == 2);
   GX_CHECK(levels[2].width == 2 && levels[2].height == 1);
   GX_CHECK(levels[3].width == 1 && levels[3].height == 1);

   /* Bad sizes and no room. */
   GX_CHECK(gx_texture_mip_chain(0, 4, levels, GX_TEXTURE_MAX_LEVELS) == 0u);
   GX_CHECK(gx_texture_mip_chain(4, 4, NULL, GX_TEXTURE_MAX_LEVELS) == 0u);
   GX_CHECK(gx_texture_mip_chain(4, 4, levels, 1) == 1u);
   GX_CHECK(gx_texture_mip_chain(1024, 1024, levels, 3) == 3u);
}

GX_TEST(texture_image_lods_follow_the_min_lod)
{
   gx_texture_map m = map(0x9000u, 8, 8, 4);
   /* A range that starts at 0 samples the whole chain. */
   m.min_lod = 0;
   GX_CHECK(gx_texture_image_lods(&m) == 4u);
   m.min_lod = 0x08; /* 0.5 */
   GX_CHECK(gx_texture_image_lods(&m) == 4u);
   /* One that starts at or above 1.0 asks for level 0 only. */
   m.min_lod = 0x10; /* 1.0 */
   GX_CHECK(gx_texture_image_lods(&m) == 1u);
   m.min_lod = 0x40; /* 4.0 */
   GX_CHECK(gx_texture_image_lods(&m) == 1u);
   /* A 1x1 image has one level whatever the range. */
   m.width = 1;
   m.height = 1;
   m.min_lod = 0;
   GX_CHECK(gx_texture_image_lods(&m) == 1u);
   GX_CHECK(gx_texture_image_lods(NULL) == 1u);
}
