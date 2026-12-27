/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copies of the EFB used as textures, and frames joined to keep them. */
#include "test.h"

#include <string.h>

#include "gx/efb_textures.h"
#include "gx/frame_textures.h"

/* Guest memory at 0x9000: room for an 8x8 RGBA8 image and a second one. */
static uint8_t s_memory[0x400];
static gx_frame s_frame;
static gx_frame s_later;
static gx_frame_builder s_builder;
static gx_fifo_decoder s_decoder;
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

static void
setup(void)
{
   memset(s_memory, 0, sizeof(s_memory));
   gx_texture_cache_reset(&s_cache);
   gx_frame_clear(&s_frame);
   gx_frame_clear(&s_later);
   memset(&s_builder, 0, sizeof(s_builder));
   s_builder.memory_read = read_memory;
}

/* A copy of an 8x8 part of the EFB to an RGBA8 texture. */
static gx_efb_copy
copy_to(uint32_t address)
{
   gx_efb_copy copy;
   memset(&copy, 0, sizeof(copy));
   copy.width = 8;
   copy.height = 8;
   copy.dest_address = address;
   copy.pixel_format = 12; /* RGBA8 is 6; the register rotates it. */
   return copy;
}

/* A state that samples an 8x8 texture. */
static void
sample(gx_frame *frame, uint32_t address, unsigned format)
{
   gx_draw_state *state = &frame->states[frame->state_count++];
   memset(state, 0, sizeof(*state));
   state->texmaps = 1;
   state->maps[0].address = address;
   state->maps[0].width = 8;
   state->maps[0].height = 8;
   state->maps[0].format = (uint8_t) format;
}

static bool
build(void)
{
   return gx_frame_textures_build_cached(&s_textures, &s_frame, &s_builder, s_pool,
                                         sizeof(s_pool), &s_cache);
}

GX_TEST(efb_copy_texture_format_undoes_the_registers_rotation)
{
   gx_efb_copy copy = copy_to(0);
   GX_CHECK(gx_efb_copy_texture_format(&copy) == 6u); /* RGBA8 */
   copy.pixel_format = 8;
   GX_CHECK(gx_efb_copy_texture_format(&copy) == 4u); /* RGB565 */
   copy.pixel_format = 1;
   GX_CHECK(gx_efb_copy_texture_format(&copy) == 8u);
}

GX_TEST(efb_texture_is_sampled_in_its_frame_and_in_later_ones)
{
   setup();
   s_frame.copies[s_frame.copy_count++] = copy_to(0x9000u);
   sample(&s_frame, 0x9000u, 6);
   sample(&s_frame, 0x9100u, 6);
   GX_CHECK(build());
   GX_CHECK(s_textures.count == 2u);
   GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_EFB);
   GX_CHECK(s_textures.copy_slot[0] == s_textures.textures[0].cache_slot);
   GX_CHECK(s_textures.copy_slot[1] == GX_FRAME_NO_TEXTURE);
   /* Not decoded, and not taken for the image beside it. */
   GX_CHECK(!s_textures.textures[0].decoded);
   GX_CHECK(s_textures.textures[1].state == GX_FRAME_TEXTURE_NEW);

   s_frame.copy_count = 0;
   GX_CHECK(build());
   GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_EFB);
   GX_CHECK(s_textures.copy_slot[0] == GX_FRAME_NO_TEXTURE);
}

GX_TEST(efb_texture_ends_when_the_guest_writes_an_image_there)
{
   setup();
   s_frame.copies[s_frame.copy_count++] = copy_to(0x9000u);
   sample(&s_frame, 0x9000u, 6);
   GX_CHECK(build());
   s_frame.copy_count = 0;
   s_memory[0x40] = 0xFF;
   GX_CHECK(build());
   GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_NEW);
   GX_CHECK(s_textures.textures[0].decoded);
   /* And it does not come back when the memory does. */
   s_memory[0x40] = 0;
   GX_CHECK(build());
   GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_CACHED);
}

GX_TEST(efb_texture_replaces_an_image_decoded_from_the_same_address)
{
   setup();
   sample(&s_frame, 0x9000u, 6);
   GX_CHECK(build());
   GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_NEW);
   s_frame.copies[s_frame.copy_count++] = copy_to(0x9000u);
   GX_CHECK(build());
   GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_EFB);
   GX_CHECK(s_cache.invalidated == 1u);
}

GX_TEST(efb_texture_needs_a_supported_copy_of_the_same_shape)
{
   setup();
   gx_efb_copy copy = copy_to(0x9000u);
   GX_CHECK(gx_efb_copy_supported(&copy));
   GX_CHECK(!gx_efb_copy_converts(&copy));
   copy.half_scale = true;
   GX_CHECK(gx_efb_copy_supported(&copy) && gx_efb_copy_converts(&copy));
   copy = copy_to(0x9000u);
   copy.efb_format = 3;
   GX_CHECK(gx_efb_copy_supported(&copy) && gx_efb_copy_converts(&copy));
   copy = copy_to(0x9000u);
   copy.pixel_format = 13; /* 0xE: no such format */
   GX_CHECK(!gx_efb_copy_supported(&copy));
   copy = copy_to(0x9000u);
   copy.src_x = 640;
   GX_CHECK(!gx_efb_copy_supported(&copy));
   copy.src_x = 0;
   copy.src_y = 528;
   GX_CHECK(!gx_efb_copy_supported(&copy));
   copy = copy_to(0x9000u);
   copy.to_xfb = true;
   GX_CHECK(!gx_efb_copy_supported(&copy));

   s_frame.copies[s_frame.copy_count++] = copy_to(0x9000u);
   sample(&s_frame, 0x9000u, 4);
   GX_CHECK(build());
   GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_NEW);
   /* An unsupported copy to the address ends the one before. */
   s_frame.states[0].maps[0].format = 6;
   GX_CHECK(build());
   GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_EFB);
   s_frame.copies[0].pixel_format = 13;
   GX_CHECK(build());
   GX_CHECK(s_textures.copy_slot[0] == GX_FRAME_NO_TEXTURE);
   GX_CHECK(s_textures.textures[0].state != GX_FRAME_TEXTURE_EFB);
}

/* Neverball saves the picture as 800x600, more than the EFB has. The shader
 * makes such a copy, because it can repeat the pixels at the edge. */
GX_TEST(efb_texture_can_reach_past_the_edge_of_the_efb)
{
   setup();
   gx_efb_copy copy = copy_to(0x9000u);
   copy.width = 800;
   copy.height = 600;
   GX_CHECK(gx_efb_copy_supported(&copy) && gx_efb_copy_converts(&copy));
   gx_efb_image image;
   gx_efb_copy_image(&copy, &image);
   GX_CHECK(image.width == 800u && image.height == 600u && image.format == 6u);
   copy.width = 640;
   copy.height = 528;
   GX_CHECK(gx_efb_copy_supported(&copy) && !gx_efb_copy_converts(&copy));
   copy.src_y = 1;
   GX_CHECK(gx_efb_copy_supported(&copy) && gx_efb_copy_converts(&copy));
}

/* A greyscale copy at half size, sampled as the I8 image it makes. */
GX_TEST(efb_texture_has_the_size_and_format_that_the_copy_makes)
{
   setup();
   gx_efb_copy copy = copy_to(0x9000u);
   copy.width = 16;
   copy.height = 16;
   copy.half_scale = true;
   copy.pixel_format = 2; /* I8 */
   s_frame.copies[s_frame.copy_count++] = copy;
   sample(&s_frame, 0x9000u, 1);
   GX_CHECK(build());
   GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_EFB);

   /* Z16 is copied as format 0xB and sampled as IA8. */
   copy = copy_to(0x9000u);
   copy.efb_format = 3;
   copy.pixel_format = 7;
   s_frame.copies[0] = copy;
   s_frame.states[0].maps[0].format = 3;
   GX_CHECK(build());
   GX_CHECK(s_textures.textures[0].state == GX_FRAME_TEXTURE_EFB);
}

GX_TEST(efb_textures_keep_one_slot_per_address_and_replace_the_oldest)
{
   setup();
   uint8_t slots[GX_FRAME_MAX_COPIES];
   s_frame.copy_count = 1;
   for (uint32_t i = 0; i < GX_EFB_TEXTURES; i++) {
      s_frame.copies[0] = copy_to(0x10000u + i * 0x1000u);
      gx_efb_textures_take(&s_cache, &s_frame, &s_builder, slots);
      GX_CHECK(slots[0] == i);
   }
   s_frame.copies[0] = copy_to(0x10000u);
   gx_efb_textures_take(&s_cache, &s_frame, &s_builder, slots);
   GX_CHECK(slots[0] == 0u);
   s_frame.copies[0] = copy_to(0x90000u);
   gx_efb_textures_take(&s_cache, &s_frame, &s_builder, slots);
   GX_CHECK(slots[0] == 1u);
}

GX_TEST(frame_append_keeps_both_frames_draws_and_copies_in_order)
{
   setup();
   s_frame.draw_count = 2;
   s_frame.vertex_count = 6;
   s_frame.texcoord_count = 3;
   sample(&s_frame, 0x9000u, 6);
   s_frame.copies[0] = copy_to(0x9000u);
   s_frame.copies[0].draw_index = 1;
   s_frame.copy_count = 1;
   GX_CHECK(gx_frame_copies_to_texture(&s_frame));

   s_later.draw_count = 1;
   s_later.draws[0] = (gx_frame_draw) { 2, 0, 3, 0, 0 };
   s_later.vertex_count = 3;
   s_later.vertices[0].position[0] = 5.0f;
   s_later.texcoord_count = 3;
   s_later.texcoords[0][1] = 7.0f;
   sample(&s_later, 0x9100u, 6);
   s_later.copies[0] = copy_to(0);
   s_later.copies[0].to_xfb = true;
   s_later.copies[0].draw_index = 1;
   s_later.copy_count = 1;
   GX_CHECK(!gx_frame_copies_to_texture(&s_later));

   GX_CHECK(gx_frame_append(&s_frame, &s_later));
   GX_CHECK(s_frame.draw_count == 3u && s_frame.state_count == 2u);
   GX_CHECK(s_frame.shown_first == 2u);
   GX_CHECK(s_frame.draws[2].first == 6u && s_frame.draws[2].state == 1u);
   GX_CHECK(s_frame.draws[2].texcoord_first == 3u);
   GX_CHECK(s_frame.vertices[6].position[0] == 5.0f);
   GX_CHECK(s_frame.texcoords[3][1] == 7.0f);
   GX_CHECK(s_frame.states[1].maps[0].address == 0x9100u);
   GX_CHECK(s_frame.copies[0].draw_index == 1u && s_frame.copies[1].draw_index == 3u);

   s_later.draw_count = GX_FRAME_MAX_DRAWS - 2u;
   GX_CHECK(!gx_frame_append(&s_frame, &s_later));
   GX_CHECK(s_frame.draw_count == 3u && s_frame.vertex_count == 9u);
}

GX_TEST(frame_records_repeated_empty_screens_once)
{
   setup();
   GX_CHECK(gx_frame_builder_init(&s_builder, &s_decoder, &s_frame));
   for (unsigned i = 0; i < 2u * GX_FRAME_MAX_COPIES; i++) {
      gx_frame_builder_on_bp(&s_builder, 0x52, 0x4800u); /* to the XFB, clear */
   }
   GX_CHECK(s_frame.copy_count == 1u && s_frame.dropped_copies == 0u);
   gx_frame_builder_on_bp(&s_builder, 0x52, 0x4000u); /* to the XFB, no clear */
   GX_CHECK(s_frame.copy_count == 1u && s_frame.copies[0].clear);
   gx_frame_builder_on_bp(&s_builder, 0x52, 0x0060u); /* to an RGBA8 texture */
   GX_CHECK(s_frame.copy_count == 2u && !s_frame.copies[1].to_xfb);
   gx_frame_builder_on_bp(&s_builder, 0x52, 0x4000u);
   GX_CHECK(s_frame.copy_count == 3u);
}

GX_TEST(frame_copies_previous_only_before_its_draws_and_clears)
{
   setup();
   GX_CHECK(!gx_frame_copies_previous(&s_frame));
   s_frame.copies[0] = copy_to(0x9000u);
   s_frame.copy_count = 1;
   GX_CHECK(gx_frame_copies_previous(&s_frame));
   s_frame.copies[0].draw_index = 1;
   GX_CHECK(!gx_frame_copies_previous(&s_frame));
   s_frame.copies[0].draw_index = 0;
   s_frame.copies[1] = s_frame.copies[0];
   s_frame.copies[0].to_xfb = true;
   s_frame.copy_count = 2;
   GX_CHECK(gx_frame_copies_previous(&s_frame));
   s_frame.copies[0].clear = true;
   GX_CHECK(!gx_frame_copies_previous(&s_frame));
}
