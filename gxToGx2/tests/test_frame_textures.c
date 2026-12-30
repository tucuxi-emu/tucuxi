/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Decoding a frame's textures for a renderer on another thread. */
#include "test.h"

#include <string.h>

#include "gx/frame_textures.h"

/* Guest memory at 0x9000: a 4x4 RGB565 image (pure red), an 8x4 C8 image
 * (texel i reads index i & 3) at 0x9100 and its RGB5A3 palette at 0x9200. */
static uint8_t s_memory[0x400];
static uint8_t s_tmem[GX_TMEM_TLUT_SIZE];
static gx_frame s_frame;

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

static void
setup(gx_frame_builder *builder, gx_fifo_decoder *decoder)
{
   memset(s_memory, 0, sizeof(s_memory));
   for (unsigned i = 0; i < 16; i++) {
      s_memory[i * 2u] = 0xF8; /* RGB565 0xF800: red */
   }
   for (unsigned i = 0; i < 32; i++) {
      s_memory[0x100u + i] = (uint8_t) (i & 3u);
   }
   /* Palette entries 0-3: opaque RGB555 black, red, green, blue. */
   static const uint16_t palette[4] = { 0x8000, 0xFC00, 0x83E0, 0x801F };
   for (unsigned i = 0; i < 4; i++) {
      s_memory[0x200u + i * 2u] = (uint8_t) (palette[i] >> 8);
      s_memory[0x200u + i * 2u + 1u] = (uint8_t) palette[i];
   }
   GX_CHECK(gx_fifo_decoder_init(decoder, NULL));
   GX_CHECK(gx_frame_builder_init(builder, decoder, &s_frame));
   gx_frame_builder_set_memory(builder, read_memory, NULL);
   gx_frame_builder_set_tmem(builder, s_tmem);
   /* GX_LoadTlut: 32 bytes from 0x9200 into TLUT offset 0x200 (0x40000). */
   gx_frame_builder_on_bp(builder, 0x64, 0x9200u >> 5);
   gx_frame_builder_on_bp(builder, 0x65, 0x200u | (1u << 10));
   GX_CHECK(builder->tlut_copies == 1u);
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

/* State 0 samples the red image; state 1 the same image with another wrap
 * mode in map 0 and the C8 image in map 1; state 2 an unreadable image. */
static void
fill_frame(void)
{
   gx_frame_clear(&s_frame);
   s_frame.state_count = 3;
   memset(s_frame.states, 0, 3 * sizeof(s_frame.states[0]));
   s_frame.states[0].texmaps = 0x01;
   s_frame.states[0].maps[0] = map(0x9000u, 4, 4, 4);
   s_frame.states[1].texmaps = 0x03;
   s_frame.states[1].maps[0] = map(0x9000u, 4, 4, 4);
   s_frame.states[1].maps[0].wrap_s = 1;
   s_frame.states[1].maps[1] = map(0x9100u, 8, 4, 9);
   s_frame.states[2].texmaps = 0x04;
   s_frame.states[2].maps[2] = map(0x00100000u, 4, 4, 4);
}

static gx_frame_textures s_textures;
static uint8_t s_pool[4096];

GX_TEST(frame_textures_decode_each_image_once_and_index_it_per_state)
{
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   setup(&builder, &decoder);
   fill_frame();

   GX_CHECK(gx_frame_textures_build(&s_textures, &s_frame, &builder, s_pool, sizeof(s_pool)));
   /* Red image (shared by states 0 and 1), C8 image, unreadable image. */
   GX_CHECK(s_textures.count == 3u);
   GX_CHECK(s_textures.index[0][0] == 0u);
   GX_CHECK(s_textures.index[1][0] == 0u);
   GX_CHECK(s_textures.index[1][1] == 1u);
   GX_CHECK(s_textures.index[2][2] == 2u);
   GX_CHECK(s_textures.index[0][1] == GX_FRAME_NO_TEXTURE);
   GX_CHECK(s_textures.index[2][0] == GX_FRAME_NO_TEXTURE);
   GX_CHECK(s_textures.failed == 1u);
   GX_CHECK(s_textures.pool_used == 4u * 4u * 4u + 8u * 4u * 4u);

   const uint8_t *red = gx_frame_texture_texels(&s_textures, &s_textures.textures[0]);
   GX_CHECK(red && red[0] == 255u && red[1] == 0u && red[2] == 0u && red[3] == 255u);
   GX_CHECK(red[15 * 4] == 255u);

   /* C8 through the palette: texels 0-3 are black, red, green, blue. */
   const uint8_t *c8 = gx_frame_texture_texels(&s_textures, &s_textures.textures[1]);
   GX_CHECK(c8 != NULL);
   GX_CHECK(c8[1 * 4 + 0] == 255u && c8[1 * 4 + 1] == 0u);
   GX_CHECK(c8[2 * 4 + 1] == 255u && c8[2 * 4 + 0] == 0u);
   GX_CHECK(c8[3 * 4 + 2] == 255u);
   GX_CHECK(c8[0 * 4 + 3] == 255u && c8[0 * 4 + 0] == 0u);

   GX_CHECK(!s_textures.textures[2].decoded);
   GX_CHECK(gx_frame_texture_texels(&s_textures, &s_textures.textures[2]) == NULL);
}

GX_TEST(frame_textures_count_images_that_do_not_fit)
{
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   setup(&builder, &decoder);
   fill_frame();
   /* Room for the 4x4 image (64 bytes) only. */
   GX_CHECK(gx_frame_textures_build(&s_textures, &s_frame, &builder, s_pool, 100));
   GX_CHECK(s_textures.textures[0].decoded);
   GX_CHECK(!s_textures.textures[1].decoded);
   GX_CHECK(s_textures.failed == 2u);
   GX_CHECK(s_textures.pool_used == 64u);

   /* A palette texture without TMEM cannot decode either. */
   gx_frame_builder_set_tmem(&builder, NULL);
   GX_CHECK(gx_frame_textures_build(&s_textures, &s_frame, &builder, s_pool, sizeof(s_pool)));
   GX_CHECK(s_textures.textures[0].decoded);
   GX_CHECK(!s_textures.textures[1].decoded);
   GX_CHECK(!gx_frame_textures_build(NULL, &s_frame, &builder, s_pool, sizeof(s_pool)));
}

GX_TEST(frame_textures_records_the_cache_slot_not_the_list_index)
{
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_texture_cache cache;

   setup(&builder, &decoder);
   fill_frame();
   gx_texture_cache_reset(&cache);
   /* Occupy cache slot 0 with another image, so the frame's first texture
    * cannot take the slot equal to its list index. */
   gx_texture_image_key other;
   memset(&other, 0, sizeof(other));
   other.address = 0x12345000u;
   other.width = 8;
   other.height = 8;
   other.format = GX_TEXFMT_RGBA8;
   GX_CHECK(gx_texture_cache_take(&cache, &other, NULL));

   GX_CHECK(gx_frame_textures_build_cached(&s_textures, &s_frame, &builder, s_pool,
                                           sizeof(s_pool), &cache));
   GX_CHECK(s_textures.textures[0].cache_slot == 1u);
   GX_CHECK(s_textures.textures[1].cache_slot == 2u);
   GX_CHECK(s_textures.index[0][0] == 0u);

   /* The next frame finds the images by their cache slots and keeps them. */
   GX_CHECK(gx_frame_textures_build_cached(&s_textures, &s_frame, &builder, s_pool,
                                           sizeof(s_pool), &cache));
   GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_CACHED);
   GX_CHECK(s_textures.textures[1].state == GX_FRAME_TEXTURE_CACHED);
   GX_CHECK(s_textures.textures[0].cache_slot == 1u);
   GX_CHECK(s_textures.textures[1].cache_slot == 2u);
   GX_CHECK(s_textures.cached == 2u);
   GX_CHECK(s_textures.pool_used == 0u);
}

GX_TEST(frame_textures_drop_maps_past_the_texture_limit)
{
   enum { STATES = GX_FRAME_MAX_TEXTURES + 8 };
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   setup(&builder, &decoder);
   /* Each state samples a different (unreadable) image. */
   gx_frame_clear(&s_frame);
   s_frame.state_count = STATES;
   memset(s_frame.states, 0, STATES * sizeof(s_frame.states[0]));
   for (unsigned s = 0; s < STATES; s++) {
      s_frame.states[s].texmaps = 0x01;
      s_frame.states[s].maps[0] = map(0x00200000u + s * 0x100u, 4, 4, 4);
   }
   GX_CHECK(gx_frame_textures_build(&s_textures, &s_frame, &builder, s_pool, sizeof(s_pool)));
   GX_CHECK(s_textures.count == GX_FRAME_MAX_TEXTURES);
   GX_CHECK(s_textures.dropped == 8u);
   GX_CHECK(s_textures.index[STATES - 1][0] == GX_FRAME_NO_TEXTURE);
   GX_CHECK(s_textures.index[GX_FRAME_MAX_TEXTURES - 1u][0] == GX_FRAME_MAX_TEXTURES - 1u);
}

GX_TEST(frame_textures_hold_a_menu_that_draws_every_letter_as_an_image)
{
   /* FCE Ultra RX: a hundred small images a frame, the same in the next. */
   enum { LETTERS = 100 };
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   static gx_texture_cache cache;
   static uint8_t pool[LETTERS * 64];

   setup(&builder, &decoder);
   gx_texture_cache_reset(&cache);
   gx_frame_clear(&s_frame);
   s_frame.state_count = LETTERS;
   memset(s_frame.states, 0, LETTERS * sizeof(s_frame.states[0]));
   for (unsigned s = 0; s < LETTERS; s++) {
      s_frame.states[s].texmaps = 0x01;
      /* All readable, and all different images: sizes tell them apart. */
      s_frame.states[s].maps[0] = map(0x9000u + (s % 25u) * 32u, 1u + s / 25u, 4, 4);
   }
   for (unsigned frame = 0; frame < 2; frame++) {
      GX_CHECK(gx_frame_textures_build_cached(&s_textures, &s_frame, &builder, pool,
                                              sizeof(pool), &cache));
      GX_CHECK(s_textures.dropped == 0u);
      GX_CHECK(s_textures.failed == 0u);
      GX_CHECK(s_textures.cached == (frame ? LETTERS : 0u));
   }
   GX_CHECK(cache.evictions == 0u);
}

GX_TEST(frame_textures_without_room_leave_the_slots_of_others_alone)
{
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_texture_cache cache;

   setup(&builder, &decoder);
   fill_frame();
   gx_texture_cache_reset(&cache);
   /* Room for the first image only. The renderer empties the slot named by
    * an image that did not decode, so it must not be one in use. */
   GX_CHECK(gx_frame_textures_build_cached(&s_textures, &s_frame, &builder, s_pool, 64, &cache));
   GX_CHECK(s_textures.textures[0].cache_slot == 0u);
   GX_CHECK(!s_textures.textures[1].decoded);
   GX_CHECK(s_textures.textures[1].cache_slot == GX_FRAME_NO_SLOT);
   GX_CHECK(s_textures.textures[2].cache_slot == GX_FRAME_NO_SLOT);
   /* The next frame has room for it. */
   GX_CHECK(gx_frame_textures_build_cached(&s_textures, &s_frame, &builder, s_pool,
                                           sizeof(s_pool), &cache));
   GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_CACHED);
   GX_CHECK(s_textures.textures[1].decoded);
   GX_CHECK(s_textures.textures[1].cache_slot == 1u);
}

GX_TEST(frame_textures_notice_any_changed_byte)
{
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_texture_cache cache;

   setup(&builder, &decoder);
   gx_texture_cache_reset(&cache);
   gx_frame_clear(&s_frame);
   s_frame.state_count = 1;
   memset(s_frame.states, 0, sizeof(s_frame.states[0]));
   s_frame.states[0].texmaps = 0x01;
   s_frame.states[0].maps[0] = map(0x9000u, 12, 4, 4); /* 96 bytes: not a multiple of 64 */
   GX_CHECK(gx_frame_textures_build_cached(&s_textures, &s_frame, &builder, s_pool,
                                           sizeof(s_pool), &cache));
   for (unsigned i = 0; i < 96; i++) {
      s_memory[i] ^= 0x01u;
      builder.texture_invalidates++;
      GX_CHECK(gx_frame_textures_build_cached(&s_textures, &s_frame, &builder, s_pool,
                                              sizeof(s_pool), &cache));
      GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_NEW);
   }
   builder.texture_invalidates++;
   GX_CHECK(gx_frame_textures_build_cached(&s_textures, &s_frame, &builder, s_pool,
                                           sizeof(s_pool), &cache));
   GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_CACHED);
}

/* The red image is state 0's: whether the build decoded it again. */
static bool
red_image_is_new(gx_frame_builder *builder, gx_texture_cache *cache)
{
   GX_CHECK(gx_frame_textures_build_cached(&s_textures, &s_frame, builder, s_pool,
                                           sizeof(s_pool), cache));
   return s_textures.textures[s_textures.index[0][0]].state == GX_FRAME_TEXTURE_NEW;
}

GX_TEST(frame_textures_decode_rewritten_texels_after_an_invalidate)
{
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_texture_cache cache;

   setup(&builder, &decoder);
   fill_frame();
   gx_texture_cache_reset(&cache);
   GX_CHECK(red_image_is_new(&builder, &cache));
   const uint16_t slot = s_textures.textures[0].cache_slot;

   /* New texels at the address: the last one turns blue. A Wii may go on
    * using what TMEM holds until the guest invalidates it. */
   s_memory[30] = 0x00;
   s_memory[31] = 0x1F;
   GX_CHECK(!red_image_is_new(&builder, &cache));

   /* GX_InvalidateTexAll. */
   gx_frame_builder_on_bp(&builder, 0x66, 0x001000u);
   gx_frame_builder_on_bp(&builder, 0x66, 0x001100u);
   GX_CHECK(red_image_is_new(&builder, &cache));
   GX_CHECK(s_textures.textures[0].decoded);
   GX_CHECK(s_textures.textures[0].cache_slot == slot);
   const uint8_t *texels = gx_frame_texture_texels(&s_textures, &s_textures.textures[0]);
   GX_CHECK(texels[0] == 0xFF && texels[2] == 0x00);
   GX_CHECK(texels[60] == 0x00 && texels[62] == 0xFF);

   /* The other image did not change, so it stays. */
   GX_CHECK(s_textures.textures[s_textures.index[1][1]].state == GX_FRAME_TEXTURE_CACHED);

   /* An invalidate with nothing rewritten decodes nothing. */
   gx_frame_builder_on_bp(&builder, 0x66, 0x001000u);
   GX_CHECK(!red_image_is_new(&builder, &cache));
}

/* An 8x8 RGB565 image, red, with a green 4x4, a blue 2x2 and a white 1x1. */
static gx_texture_map
image_with_levels(void)
{
   static const uint8_t color[4][2] = { { 0xF8, 0x00 }, { 0x07, 0xE0 }, { 0x00, 0x1F }, { 0xFF, 0xFF } };
   uint8_t *texels = s_memory;
   for (unsigned level = 0; level < 4; level++) {
      for (unsigned i = 0; i < (level == 0 ? 64u : 16u); i++) {
         *texels++ = color[level][0];
         *texels++ = color[level][1];
      }
   }
   gx_texture_map m = map(0x9000u, 8, 8, 4);
   m.mip_filter = 1;
   m.max_lod = 0xA0;
   return m;
}

GX_TEST(frame_textures_decode_the_programs_own_levels)
{
   static gx_texture_cache cache;
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_texture_cache_reset(&cache);
   setup(&builder, &decoder);
   gx_frame_clear(&s_frame);
   s_frame.state_count = 1;
   memset(s_frame.states, 0, sizeof(s_frame.states[0]));
   s_frame.states[0].texmaps = 0x01;
   s_frame.states[0].maps[0] = image_with_levels();

   GX_CHECK(gx_frame_textures_build_cached(&s_textures, &s_frame, &builder, s_pool,
                                           sizeof(s_pool), &cache));
   GX_CHECK(s_textures.count == 1u && s_textures.pool_used == 85u * 4u);
   const uint8_t *t = gx_frame_texture_texels(&s_textures, &s_textures.textures[0]);
   GX_CHECK(t != NULL);
   GX_CHECK(t[0] == 255u && t[63 * 4] == 255u && t[63 * 4 + 1] == 0u);
   GX_CHECK(t[64 * 4 + 1] == 255u && t[79 * 4 + 1] == 255u && t[64 * 4] == 0u);
   GX_CHECK(t[80 * 4 + 2] == 255u && t[80 * 4] == 0u && t[83 * 4 + 2] == 255u);
   GX_CHECK(t[84 * 4] == 255u && t[84 * 4 + 1] == 255u && t[84 * 4 + 2] == 255u);

   /* A change to a smaller level alone is noticed too. */
   gx_frame_builder_on_bp(&builder, GX_BP_TEX_INVALIDATE, 0);
   GX_CHECK(gx_frame_textures_build_cached(&s_textures, &s_frame, &builder, s_pool,
                                           sizeof(s_pool), &cache));
   GX_CHECK(s_textures.cached == 1u);
   s_memory[128u + 2u * 32u] = 0x12;
   gx_frame_builder_on_bp(&builder, GX_BP_TEX_INVALIDATE, 0);
   GX_CHECK(gx_frame_textures_build_cached(&s_textures, &s_frame, &builder, s_pool,
                                           sizeof(s_pool), &cache));
   GX_CHECK(s_textures.cached == 0u && s_textures.textures[0].decoded);
}

/* Guest memory that knows which of its bytes were written, and when. */
static uint32_t s_epoch;
static uint32_t s_written; /* The epoch of the last known write to the red image. */

static uint32_t
next_epoch(void *user)
{
   (void) user;
   return s_epoch++;
}

static bool
written_since(void *user, uint32_t address, uint32_t size, uint32_t epoch)
{
   (void) user;
   return address <= 0x901Fu && address + size > 0x9000u && s_written > epoch;
}

static void
turn_blue(void)
{
   s_memory[30] = 0x00;
   s_memory[31] = 0x1F;
}

GX_TEST(frame_textures_read_only_written_texels_again)
{
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_texture_cache cache;

   setup(&builder, &decoder);
   s_epoch = 1;
   s_written = 0;
   gx_frame_builder_set_writes(&builder, next_epoch, written_since);
   fill_frame();
   gx_texture_cache_reset(&cache);
   GX_CHECK(red_image_is_new(&builder, &cache));

   /* Invalidated, but nothing written: the texels are not looked at. */
   gx_frame_builder_on_bp(&builder, 0x66, 0x001000u);
   GX_CHECK(!red_image_is_new(&builder, &cache));
   GX_CHECK(cache.compared == 0u);

   /* Written with what was there: looked at once, and still the same. */
   s_written = s_epoch;
   gx_frame_builder_on_bp(&builder, 0x66, 0x001000u);
   GX_CHECK(!red_image_is_new(&builder, &cache));
   GX_CHECK(cache.compared == 1u);
   gx_frame_builder_on_bp(&builder, 0x66, 0x001000u);
   GX_CHECK(!red_image_is_new(&builder, &cache));
   GX_CHECK(cache.compared == 1u);

   /* Written before the invalidate, in an earlier frame: not forgotten. */
   turn_blue();
   s_written = s_epoch;
   GX_CHECK(!red_image_is_new(&builder, &cache));
   gx_frame_builder_on_bp(&builder, 0x66, 0x001000u);
   GX_CHECK(red_image_is_new(&builder, &cache));
}

GX_TEST(frame_textures_find_a_write_nobody_noted)
{
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_texture_cache cache;

   setup(&builder, &decoder);
   s_epoch = 1;
   s_written = 0;
   gx_frame_builder_set_writes(&builder, next_epoch, written_since);
   fill_frame();
   gx_texture_cache_reset(&cache);
   GX_CHECK(red_image_is_new(&builder, &cache));

   turn_blue();
   bool found = false;
   for (unsigned i = 0; i < GX_TEXTURE_TRUSTED_CHECKS + 1u && !found; i++) {
      gx_frame_builder_on_bp(&builder, 0x66, 0x001000u);
      found = red_image_is_new(&builder, &cache);
   }
   GX_CHECK(found);
}

/* An image in the last slot of 16 was read again at every check. */
GX_TEST(frame_textures_trust_every_slot_as_long)
{
   for (unsigned before = 0; before <= GX_TEXTURE_TRUSTED_CHECKS; before++) {
      gx_fifo_decoder decoder;
      gx_frame_builder builder;
      static gx_texture_cache cache;

      setup(&builder, &decoder);
      s_epoch = 1;
      s_written = 0;
      gx_frame_builder_set_writes(&builder, next_epoch, written_since);
      fill_frame();
      s_frame.state_count = 1;
      gx_texture_cache_reset(&cache);
      for (unsigned i = 0; i < before; i++) {
         gx_texture_image_key other;
         memset(&other, 0, sizeof(other));
         other.address = 0x20000u + i * 0x1000u;
         GX_CHECK(gx_texture_cache_take(&cache, &other, NULL));
      }
      GX_CHECK(red_image_is_new(&builder, &cache));
      for (unsigned i = 0; i < 4u * (GX_TEXTURE_TRUSTED_CHECKS + 1u); i++) {
         gx_frame_builder_on_bp(&builder, 0x66, 0x001000u);
         GX_CHECK(!red_image_is_new(&builder, &cache));
      }
      GX_CHECK(cache.compared == 4u);
   }
}

/* A primitive without vertex data: enough for the builder to make a draw. */
static void
draw_points(gx_frame_builder *builder)
{
   static const uint8_t none[4];
   gx_primitive_command command;
   memset(&command, 0, sizeof(command));
   command.primitive = GX_PRIMITIVE_POINTS;
   command.count = 1;
   gx_frame_builder_on_primitive(builder, &command, none);
}

/* Load four colours, opaque RGB555, at 0x40000. */
static void
load_palette(gx_frame_builder *builder, const uint16_t colors[4])
{
   for (unsigned i = 0; i < 4; i++) {
      s_memory[0x200u + i * 2u] = (uint8_t) (colors[i] >> 8);
      s_memory[0x200u + i * 2u + 1u] = (uint8_t) colors[i];
   }
   gx_frame_builder_on_bp(builder, 0x64, 0x9200u >> 5);
   gx_frame_builder_on_bp(builder, 0x65, 0x200u | (1u << 10));
}

/* The C8 image in map 0, in one TEV stage. */
static void
use_c8_image(gx_frame_builder *builder)
{
   gx_frame_builder_on_bp(builder, 0x00, 0x000000u); /* one stage */
   gx_frame_builder_on_bp(builder, 0x28, 0x000040u); /* it samples map 0 */
   gx_frame_builder_on_bp(builder, 0x88, 0x900C07u);
   gx_frame_builder_on_bp(builder, 0x94, 0x9100u >> 5);
   gx_frame_builder_on_bp(builder, 0x98, 0x200u | (2u << 10));
}

static const uint8_t *
texel(unsigned state, unsigned index)
{
   const uint8_t entry = s_textures.index[state][0];
   if (entry == GX_FRAME_NO_TEXTURE) {
      return NULL;
   }
   const uint8_t *t = gx_frame_texture_texels(&s_textures, &s_textures.textures[entry]);
   return t ? t + index * 4u : NULL;
}

/* Ace Attorney (WiiWare) loads one palette after another into the same place
 * and draws with each. All were drawn with the last. */
GX_TEST(frame_textures_use_the_palette_each_draw_saw)
{
   static const uint16_t red[4] = { 0x8000, 0xFC00, 0xFC00, 0xFC00 };
   static const uint16_t blue[4] = { 0x8000, 0x801F, 0x801F, 0x801F };
   static gx_texture_cache cache;
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   setup(&builder, &decoder);
   gx_texture_cache_reset(&cache);
   use_c8_image(&builder);

   load_palette(&builder, red);
   draw_points(&builder);
   load_palette(&builder, blue);
   draw_points(&builder);
   load_palette(&builder, red);
   draw_points(&builder);
   GX_CHECK(s_frame.dropped_draws == 0u);
   GX_CHECK(s_frame.state_count == 3u);

   GX_CHECK(gx_frame_textures_build_cached(&s_textures, &s_frame, &builder, s_pool,
                                           sizeof(s_pool), &cache));
   GX_CHECK(s_textures.count == 2u);
   GX_CHECK(s_textures.index[0][0] == s_textures.index[2][0]);
   const uint8_t *first = texel(0, 1);
   const uint8_t *second = texel(1, 1);
   GX_CHECK(first && first[0] == 255u && first[2] == 0u);
   GX_CHECK(second && second[0] == 0u && second[2] == 255u);

   /* Loading both again changes nothing: neither is decoded again. */
   gx_frame_clear(&s_frame);
   load_palette(&builder, blue);
   draw_points(&builder);
   load_palette(&builder, red);
   draw_points(&builder);
   GX_CHECK(gx_frame_textures_build_cached(&s_textures, &s_frame, &builder, s_pool,
                                           sizeof(s_pool), &cache));
   GX_CHECK(s_textures.count == 2u && s_textures.cached == 2u);
}

/* The same palette loaded again is no new state. */
GX_TEST(frame_builder_keeps_the_state_when_a_palette_is_loaded_again)
{
   static const uint16_t red[4] = { 0x8000, 0xFC00, 0xFC00, 0xFC00 };
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   setup(&builder, &decoder);
   use_c8_image(&builder);
   load_palette(&builder, red);
   draw_points(&builder);
   load_palette(&builder, red);
   draw_points(&builder);
   GX_CHECK(s_frame.state_count == 1u);
   GX_CHECK(builder.states_built == 1u);
}

/* A picture that fades has a new palette every frame. The versions nobody
 * draws any more must not fill the cache. */
GX_TEST(frame_textures_replace_old_versions_of_a_fading_image)
{
   static gx_texture_cache cache;
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   setup(&builder, &decoder);
   gx_texture_cache_reset(&cache);
   use_c8_image(&builder);
   for (unsigned frame = 0; frame < 300; frame++) {
      const uint16_t shade = (uint16_t) (0x8000u + frame);
      const uint16_t colors[4] = { shade, shade, shade, shade };
      gx_frame_clear(&s_frame);
      load_palette(&builder, colors);
      draw_points(&builder);
      GX_CHECK(gx_frame_textures_build_cached(&s_textures, &s_frame, &builder, s_pool,
                                              sizeof(s_pool), &cache));
      GX_CHECK(s_textures.textures[0].decoded);
   }
   unsigned used = 0;
   for (unsigned i = 0; i < GX_TEXTURE_CACHE_SLOTS; i++) {
      used += cache.entries[i].used;
   }
   GX_CHECK(used <= GX_TEXTURE_PALETTE_AGE + 1u);
   GX_CHECK(cache.evictions == 0u);
}
