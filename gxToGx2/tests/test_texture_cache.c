/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The decoded-texture cache across frames, and mip generation. */
#include "test.h"

#include <string.h>

#include "gx/frame_textures.h"
#include "gx/texture_cache.h"

/* Guest memory at 0x9000: a 4x4 RGB565 image (pure red), an 8x4 C8 image
 * (texel i reads index i & 3) at 0x9100 and its RGB5A3 palette at 0x9200. */
static uint8_t s_memory[0x400];
static uint8_t s_tmem[GX_TMEM_TLUT_SIZE];
static gx_frame s_frame;
static gx_frame_builder s_builder;
static gx_texture_cache s_cache;
static gx_frame_textures s_textures;
static uint8_t s_pool[4096];

static const uint8_t *
read_memory(void *user, uint32_t address, uint32_t size)
{
   (void) user;
   if (address < 0x9000u || address - 0x9000u > sizeof(s_memory) ||
       size > sizeof(s_memory) - (address - 0x9000u)) {
      return NULL;
   }
   return &s_memory[address - 0x9000u];
}

static gx_texture_map
map(uint32_t address, unsigned width, unsigned height, unsigned format)
{
   gx_texture_map m;
   memset(&m, 0, sizeof(m));
   m.address = address;
   m.width = (uint16_t) width;
   m.height = (uint16_t) height;
   m.format = (uint8_t) format;
   if (gx_texture_uses_tlut(format)) {
      m.tlut_offset = 0x40000u;
      m.tlut_format = 2; /* RGB5A3 */
   }
   return m;
}

static void
setup(void)
{
   memset(s_memory, 0, sizeof(s_memory));
   for (unsigned i = 0; i < 16; i++) {
      s_memory[i * 2u] = 0xF8; /* RGB565 0xF800: red */
   }
   for (unsigned i = 0; i < 32; i++) {
      s_memory[0x100u + i] = (uint8_t) (i & 3u);
   }
   static const uint16_t palette[4] = { 0x8000, 0xFC00, 0x83E0, 0x801F };
   for (unsigned i = 0; i < 4; i++) {
      s_memory[0x200u + i * 2u] = (uint8_t) (palette[i] >> 8);
      s_memory[0x200u + i * 2u + 1u] = (uint8_t) palette[i];
   }
   gx_fifo_decoder decoder;
   GX_CHECK(gx_fifo_decoder_init(&decoder, NULL));
   GX_CHECK(gx_frame_builder_init(&s_builder, &decoder, &s_frame));
   gx_frame_builder_set_memory(&s_builder, read_memory, NULL);
   gx_frame_builder_set_tmem(&s_builder, s_tmem);
   gx_frame_builder_on_bp(&s_builder, 0x64, 0x9200u >> 5);
   gx_frame_builder_on_bp(&s_builder, 0x65, 0x200u | (1u << 10));
   gx_texture_cache_reset(&s_cache);
}

/* State 0 samples the red image in map 0, state 1 the C8 image in map 1. */
static void
fill_frame(void)
{
   gx_frame_clear(&s_frame);
   s_frame.state_count = 2;
   memset(s_frame.states, 0, sizeof(s_frame.states));
   s_frame.states[0].texmaps = 0x01;
   s_frame.states[0].maps[0] = map(0x9000u, 4, 4, 4);
   s_frame.states[1].texmaps = 0x02;
   s_frame.states[1].maps[1] = map(0x9100u, 8, 4, 9);
}

GX_TEST(texture_cache_build_decodes_a_new_image_once)
{
   setup();
   fill_frame();
   GX_CHECK(
      gx_frame_textures_build_cached(&s_textures, &s_frame, &s_builder, s_pool, sizeof(s_pool),
                                     &s_cache));
   GX_CHECK(s_textures.count == 2u);
   GX_CHECK(s_textures.cached == 0u);
   GX_CHECK(s_cache.misses == 2u && s_cache.hits == 0u);
   GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_NEW);
   GX_CHECK(s_textures.textures[0].decoded);
   GX_CHECK(s_textures.pool_used == 4u * 4u * 4u + 8u * 4u * 4u);

   /* The next frame's build finds both: no decode, no pool use. */
   GX_CHECK(
      gx_frame_textures_build_cached(&s_textures, &s_frame, &s_builder, s_pool, sizeof(s_pool),
                                     &s_cache));
   GX_CHECK(s_textures.count == 2u);
   GX_CHECK(s_textures.cached == 2u);
   GX_CHECK(s_textures.pool_used == 0u);
   GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_CACHED);
   GX_CHECK(!s_textures.textures[0].decoded);
   GX_CHECK(gx_frame_texture_texels(&s_textures, &s_textures.textures[0]) == NULL);
   GX_CHECK(s_textures.index[0][0] == 0u);
   GX_CHECK(s_textures.index[1][1] == 1u);
   GX_CHECK(s_cache.hits == 2u);
}

GX_TEST(texture_cache_two_maps_of_one_image_share_an_entry)
{
   setup();
   gx_frame_clear(&s_frame);
   s_frame.state_count = 2;
   memset(s_frame.states, 0, sizeof(s_frame.states));
   /* The same image with different samplers. */
   s_frame.states[0].texmaps = 0x01;
   s_frame.states[0].maps[0] = map(0x9000u, 4, 4, 4);
   s_frame.states[1].texmaps = 0x02;
   s_frame.states[1].maps[1] = map(0x9000u, 4, 4, 4);
   s_frame.states[1].maps[1].wrap_s = 1;
   GX_CHECK(
      gx_frame_textures_build_cached(&s_textures, &s_frame, &s_builder, s_pool, sizeof(s_pool),
                                     &s_cache));
   GX_CHECK(s_textures.count == 1u);
   GX_CHECK(s_textures.index[0][0] == 0u);
   GX_CHECK(s_textures.index[1][1] == 0u);
   GX_CHECK(s_textures.cached == 0u);
}

GX_TEST(texture_cache_invalidation_by_address_and_tlut)
{
   setup();
   fill_frame();
   GX_CHECK(
      gx_frame_textures_build_cached(&s_textures, &s_frame, &s_builder, s_pool, sizeof(s_pool),
                                     &s_cache));
   /* The guest rewrote the red image's texels. */
   GX_CHECK(gx_texture_cache_invalidate(&s_cache, 0x9000u) == 1u);
   GX_CHECK(s_cache.invalidated == 1u);
   GX_CHECK(
      gx_frame_textures_build_cached(&s_textures, &s_frame, &s_builder, s_pool, sizeof(s_pool),
                                     &s_cache));
   /* Decoded again; the C8 image was still held. */
   GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_NEW);
   GX_CHECK(s_textures.textures[1].state == GX_FRAME_TEXTURE_CACHED);
   GX_CHECK(s_textures.cached == 1u);

   /* A palette reload drops only the images that read it. */
   GX_CHECK(gx_texture_cache_invalidate_tlut(&s_cache, 0x40000u) == 1u);
   GX_CHECK(gx_texture_cache_invalidate(&s_cache, 0x9000u) == 1u);
   GX_CHECK(
      gx_frame_textures_build_cached(&s_textures, &s_frame, &s_builder, s_pool, sizeof(s_pool),
                                     &s_cache));
   GX_CHECK(s_textures.cached == 0u);
}

GX_TEST(texture_cache_evicts_the_least_recently_used)
{
   gx_texture_cache cache;
   gx_texture_cache_reset(&cache);
   gx_texture_image_key key;
   gx_texture_map m = map(0u, 4, 4, 4);
   uint32_t slot = 0;
   for (uint32_t i = 0; i < GX_TEXTURE_CACHE_SLOTS; i++) {
      m.address = 0x1000u + i * 0x100u;
      GX_CHECK(gx_texture_image_of(&m, &key));
      GX_CHECK(gx_texture_cache_take(&cache, &key, 1, &slot));
      GX_CHECK(slot == i);
   }
   GX_CHECK(cache.evictions == 0u);
   /* Touch the first image, so the second is now the oldest. */
   m.address = 0x1000u;
   GX_CHECK(gx_texture_image_of(&m, &key));
   GX_CHECK(gx_texture_cache_lookup(&cache, &key, &slot));
   GX_CHECK(slot == 0u);
   /* A new image takes slot 1 (address 0x1100). */
   m.address = 0x99900u;
   GX_CHECK(gx_texture_image_of(&m, &key));
   GX_CHECK(gx_texture_cache_take(&cache, &key, 1, &slot));
   GX_CHECK(slot == 1u);
   GX_CHECK(cache.evictions == 1u);
   m.address = 0x1100u;
   GX_CHECK(gx_texture_image_of(&m, &key));
   GX_CHECK(!gx_texture_cache_lookup(&cache, &key, NULL));
   GX_CHECK(gx_texture_cache_get(&cache, 0u) != NULL);
   GX_CHECK(gx_texture_cache_get(&cache, GX_TEXTURE_CACHE_SLOTS) == NULL);
   gx_texture_cache_drop(&cache, 0u);
   GX_CHECK(gx_texture_cache_get(&cache, 0u) == NULL);
}

GX_TEST(texture_cache_set_levels_and_drop)
{
   gx_texture_cache cache;
   gx_texture_cache_reset(&cache);
   gx_texture_image_key key;
   gx_texture_map m = map(0x9000u, 8, 8, 4);
   GX_CHECK(gx_texture_image_of(&m, &key));
   uint32_t slot = 0;
   GX_CHECK(gx_texture_cache_take(&cache, &key, 1, &slot));
   GX_CHECK(gx_texture_cache_get(&cache, slot)->levels == 1u);
   gx_texture_cache_set_levels(&cache, slot, 4);
   GX_CHECK(gx_texture_cache_get(&cache, slot)->levels == 4u);
   gx_texture_cache_drop(&cache, slot);
   GX_CHECK(gx_texture_cache_get(&cache, slot) == NULL);
}

GX_TEST(texture_mip_down_averages_a_2x2_box)
{
   /* A 4x4 image: rows 0 and 2 black, rows 1 and 3 white; columns likewise
    * by halves, so the 2x2 result has a 2x2 pattern under a half shift. */
   static const uint8_t source[4 * 4 * 4] = {
      0, 0, 0, 255, 255, 255, 255, 255, 0, 0, 0, 255, 255, 255, 255, 255,
      255, 255, 255, 255, 0, 0, 0, 255, 255, 255, 255, 255, 0, 0, 0, 255,
      0, 0, 0, 255, 255, 255, 255, 255, 0, 0, 0, 255, 255, 255, 255, 255,
      255, 255, 255, 255, 0, 0, 0, 255, 255, 255, 255, 255, 0, 0, 0, 255,
   };
   uint8_t dest[2 * 2 * 4];
   GX_CHECK(gx_texture_mip_down(source, 4, 4, dest, 2, 2));
   /* Each texel averages one black and one white: 127 or 128. */
   for (unsigned i = 0; i < 4; i++) {
      GX_CHECK(dest[i * 4u] == 127u || dest[i * 4u] == 128u);
      GX_CHECK(dest[i * 4u + 3] == 255u);
   }
   /* A solid image stays solid. */
   memset(dest, 0, sizeof(dest));
   static const uint8_t solid[4] = { 10, 20, 30, 40 };
   static uint8_t flat[2 * 2 * 4];
   for (unsigned i = 0; i < 4; i++) {
      memcpy(flat + i * 4u, solid, 4);
   }
   GX_CHECK(gx_texture_mip_down(flat, 2, 2, dest, 1, 1));
   GX_CHECK(dest[0] == 10u && dest[1] == 20u && dest[2] == 30u && dest[3] == 40u);
   /* Odd edges repeat the last column: a 1-wide 4-high image to 1x2. */
   static const uint8_t column[4 * 4] = { 0,   0, 0, 255, 100, 0, 0, 255,
                                          200, 0, 0, 255, 40,  0, 0, 255 };
   static uint8_t two[2 * 4];
   GX_CHECK(gx_texture_mip_down(column, 1, 4, two, 1, 2));
   /* Rows (0, 1) average to 50; rows (2, 3) to 120. */
   GX_CHECK(two[0] == 50u && two[1 * 4] == 120u);
   /* Sizes must halve. */
   GX_CHECK(!gx_texture_mip_down(source, 4, 4, dest, 4, 2));
   GX_CHECK(!gx_texture_mip_down(NULL, 4, 4, dest, 2, 2));
}
