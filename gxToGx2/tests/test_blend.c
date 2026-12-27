/* SPDX-License-Identifier: GPL-2.0-or-later */
/* How pixels are mixed into the target. */
#include "test.h"

#include <string.h>

#include "gx/blend.h"
#include "gx/shader_id.h"

static gx_draw_state
state_with(bool blend, uint8_t source, uint8_t destination)
{
   gx_draw_state state;
   memset(&state, 0, sizeof(state));
   state.gen.tev_stages = 1;
   state.blend.blend = blend;
   state.blend.source = source;
   state.blend.destination = destination;
   state.blend.color_update = true;
   state.blend.alpha_update = true;
   state.depth.test = true;
   state.depth.update = true;
   return state;
}

GX_TEST(blend_logic_ops_do_what_their_names_say)
{
   const uint8_t s = 0xCC, d = 0xAA; /* the pattern of a raster operation */
   const uint8_t expect[16] = {
      0x00,                 /* GX_LO_CLEAR */
      s & d,                /* AND */
      s & (uint8_t) ~d,     /* REVAND */
      s,                    /* COPY */
      (uint8_t) ~s & d,     /* INVAND */
      d,                    /* NOOP */
      s ^ d,                /* XOR */
      s | d,                /* OR */
      (uint8_t) ~(s | d),   /* NOR */
      (uint8_t) ~(s ^ d),   /* EQUIV */
      (uint8_t) ~d,         /* INV */
      (uint8_t) (s | ~d),   /* REVOR */
      (uint8_t) ~s,         /* INVCOPY */
      (uint8_t) (~s | d),   /* INVOR */
      (uint8_t) ~(s & d),   /* NAND */
      0xFF,                 /* SET */
   };
   for (uint8_t op = 0; op < 16; op++) {
      GX_CHECK(gx_blend_logic(op) == expect[op]);
   }
}

GX_TEST(blend_comes_before_the_logic_op)
{
   gx_blend_pass passes[2];
   gx_draw_state state = state_with(true, 4, 5);
   state.blend.logic_op = true;
   state.blend.logic = 6;
   GX_CHECK(gx_blend_passes(&state, passes) == 1u);
   GX_CHECK(passes[0].blend && passes[0].logic == GX_BLEND_COPY);
   GX_CHECK(passes[0].source == 4u && passes[0].destination == 5u);
   GX_CHECK(passes[0].color && passes[0].alpha && passes[0].depth);

   state.blend.subtract = true;
   gx_blend_passes(&state, passes);
   GX_CHECK(passes[0].subtract && passes[0].source == 1u && passes[0].destination == 1u);

   state.blend.blend = false;
   GX_CHECK(gx_blend_passes(&state, passes) == 1u);
   GX_CHECK(!passes[0].blend && passes[0].logic == 0x66u);
   state.blend.logic = 5; /* GX_LO_NOOP: only the depth */
   gx_blend_passes(&state, passes);
   GX_CHECK(!passes[0].color && !passes[0].alpha && passes[0].depth);
}

GX_TEST(blend_stores_a_fixed_alpha_in_one_pass_when_it_can)
{
   gx_blend_pass passes[2];
   gx_draw_state state = state_with(false, 0, 0);
   state.dst_alpha.enable = true;
   state.dst_alpha.value = 0x40;
   GX_CHECK(gx_blend_passes(&state, passes) == 1u);
   GX_CHECK(passes[0].fixed_alpha && passes[0].color && passes[0].alpha);
   /* The colours are added; the alpha is stored as it is. */
   state = state_with(true, 1, 1);
   state.dst_alpha.enable = true;
   GX_CHECK(gx_blend_passes(&state, passes) == 1u);
   GX_CHECK(passes[0].blend && passes[0].replace_alpha && passes[0].fixed_alpha);
}

GX_TEST(blend_draws_a_fixed_alpha_apart_from_a_colour_blended_by_alpha)
{
   gx_blend_pass passes[2];
   gx_draw_state state = state_with(true, 4, 5);
   state.dst_alpha.enable = true;
   GX_CHECK(gx_blend_passes(&state, passes) == 2u);
   GX_CHECK(passes[0].alpha && !passes[0].color && !passes[0].blend && passes[0].fixed_alpha);
   GX_CHECK(passes[1].color && !passes[1].alpha && passes[1].blend && !passes[1].fixed_alpha);
   /* The depth is written last, or the second pass would fail against it. */
   GX_CHECK(!passes[0].depth && passes[1].depth);

   /* Blended with the alpha that is there too: that is read first. */
   state.blend.destination = 6;
   GX_CHECK(gx_blend_passes(&state, passes) == 2u);
   GX_CHECK(passes[0].color && !passes[0].depth && passes[1].alpha && passes[1].depth);
   /* Without colour one pass is enough. */
   state.blend.color_update = false;
   GX_CHECK(gx_blend_passes(&state, passes) == 1u);
   GX_CHECK(passes[0].fixed_alpha && passes[0].alpha && !passes[0].color);
}

GX_TEST(blend_fixed_alpha_needs_its_own_shader)
{
   gx_shader_id plain, fixed;
   gx_draw_state state = state_with(false, 0, 0);
   GX_CHECK(gx_shader_id_from_state(&state, &plain));
   state.dst_alpha.enable = true;
   GX_CHECK(gx_shader_id_from_state(&state, &fixed));
   GX_CHECK(!gx_shader_id_equal(&plain, &fixed));
   /* The value is a uniform. */
   state.dst_alpha.value = 9;
   GX_CHECK(gx_shader_id_from_state(&state, &plain) && gx_shader_id_equal(&plain, &fixed));
}
