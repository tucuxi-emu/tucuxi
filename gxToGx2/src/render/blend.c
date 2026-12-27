/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "gx/blend.h"

#include <string.h>

/* GX_BL_* factors with an alpha in them. */
enum { BL_ONE = 1, BL_SRC_ALPHA = 4, BL_INV_SRC_ALPHA = 5, BL_DST_ALPHA = 6, BL_INV_DST_ALPHA = 7 };
enum { LO_NOOP = 5 };

uint8_t
gx_blend_logic(uint8_t logic)
{
   /* GX has a bit for each pair of source and destination bit; GX2 has a
    * raster operation, whose pattern is 0xCC for the source and 0xAA for the
    * destination. */
   return (uint8_t) ((logic & 1u ? 0x88u : 0u) |  /* both set */
                     (logic & 2u ? 0x44u : 0u) |  /* only the source */
                     (logic & 4u ? 0x22u : 0u) |  /* only the destination */
                     (logic & 8u ? 0x11u : 0u));  /* neither */
}

static bool
is_either(uint8_t factor, uint8_t a, uint8_t b)
{
   return factor == a || factor == b;
}

unsigned
gx_blend_passes(const gx_draw_state *state, gx_blend_pass out[2])
{
   const gx_blend_mode *blend = &state->blend;
   gx_blend_pass *pass = &out[0];
   memset(out, 0, 2u * sizeof(out[0]));
   pass->logic = GX_BLEND_COPY;
   pass->color = blend->color_update;
   pass->alpha = blend->alpha_update;
   /* GX writes depth only when the test is on. */
   pass->depth = state->depth.test && state->depth.update;
   pass->fixed_alpha = state->dst_alpha.enable;
   pass->replace_alpha = state->dst_alpha.enable;
   if (blend->blend) {
      pass->blend = true;
      pass->subtract = blend->subtract;
      pass->source = blend->subtract ? (uint8_t) BL_ONE : blend->source;
      pass->destination = blend->subtract ? (uint8_t) BL_ONE : blend->destination;
   } else if (blend->logic_op) {
      if (blend->logic == LO_NOOP) {
         pass->color = false;
         pass->alpha = pass->alpha && state->dst_alpha.enable;
      } else {
         pass->logic = gx_blend_logic(blend->logic);
      }
   }

   const bool blends_with_alpha =
      pass->blend && (is_either(pass->source, BL_SRC_ALPHA, BL_INV_SRC_ALPHA) ||
                      is_either(pass->destination, BL_SRC_ALPHA, BL_INV_SRC_ALPHA));
   if (!state->dst_alpha.enable || !pass->color || !blends_with_alpha) {
      return 1;
   }
   /* The alpha has a pass of its own. It comes first, unless the colour is
    * blended with the alpha that is there; the last pass writes the depth,
    * so that both are tested against the same one. */
   const bool reads_alpha = is_either(pass->source, BL_DST_ALPHA, BL_INV_DST_ALPHA) ||
                            is_either(pass->destination, BL_DST_ALPHA, BL_INV_DST_ALPHA);
   gx_blend_pass color = *pass;
   color.alpha = false;
   color.fixed_alpha = false;
   color.replace_alpha = false;
   gx_blend_pass alpha = *pass;
   alpha.blend = false;
   alpha.color = false;
   alpha.replace_alpha = false;
   out[0] = reads_alpha ? color : alpha;
   out[1] = reads_alpha ? alpha : color;
   out[0].depth = false;
   return 2;
}
