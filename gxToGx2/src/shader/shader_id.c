/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Canonical shader keys from draw states.
 */

#include "gx/shader_id.h"

#include <string.h>

uint64_t
gx_shader_hash(const uint8_t *bytes, uint32_t size)
{
   uint64_t hash = 0xCBF29CE484222325ull;
   for (uint32_t i = 0; i < size; i++) {
      hash ^= bytes[i];
      hash *= 0x100000001B3ull;
   }
   return hash;
}

static bool
color_reads(const gx_tev_combiner *c, unsigned input)
{
   return c->a == input || c->b == input || c->c == input || c->d == input;
}

static uint8_t *
put_combiner(uint8_t *p, const gx_tev_combiner *c)
{
   p[0] = c->a;
   p[1] = c->b;
   p[2] = c->c;
   p[3] = c->d;
   p[4] = c->bias;
   p[5] = c->subtract;
   p[6] = c->clamp;
   p[7] = c->scale;
   p[8] = c->dest;
   return p + 9;
}

/* Whether a stage's combiners read its texture sample. */
static bool
stage_reads_texture(const gx_tev_stage *stage)
{
   return color_reads(&stage->color, GX_CC_TEXC) || color_reads(&stage->color, GX_CC_TEXA) ||
          color_reads(&stage->alpha, GX_CA_TEXA);
}

unsigned
gx_shader_texmap_slots(const gx_draw_state *state, uint8_t slots[GX_TEXMAPS])
{
   memset(slots, 0xFF, GX_TEXMAPS);
   if (!state) {
      return 0;
   }
   const unsigned stages =
      state->gen.tev_stages > GX_TEV_STAGES ? GX_TEV_STAGES : state->gen.tev_stages;
   unsigned used = 0;
   for (unsigned i = 0; i < stages; i++) {
      const gx_tev_stage *stage = &state->stages[i];
      const unsigned map = stage->texmap & (GX_TEXMAPS - 1u);
      if (stage->texture_enabled && stage_reads_texture(stage) && slots[map] == 0xFF) {
         slots[map] = (uint8_t) used++;
      }
   }
   return used;
}

static void
put_swap(uint8_t *p, const gx_draw_state *state, unsigned table)
{
   memcpy(p, state->swap_tables[table & (GX_TEV_SWAP_TABLES - 1u)], 4);
}

bool
gx_shader_id_from_state(const gx_draw_state *state, gx_shader_id *out)
{
   if (!state || !out) {
      return false;
   }
   memset(out->key, 0, sizeof(out->key));
   const unsigned stages =
      state->gen.tev_stages > GX_TEV_STAGES ? GX_TEV_STAGES : state->gen.tev_stages;

   uint8_t *p = out->key;
   p[0] = (uint8_t) GX_SHADER_ID_VERSION;
   p[1] = (uint8_t) stages;
   p[2] = state->texcoords;
   p[3] = state->gen.color_channels;
   p[4] = state->alpha.comp0;
   p[5] = state->alpha.comp1;
   p[6] = state->alpha.logic;
   p[7] = state->dst_alpha.enable ? GX_SHADER_FIXED_ALPHA : 0;
   p += 8;

   uint8_t slots[GX_TEXMAPS];
   gx_shader_texmap_slots(state, slots);
   for (unsigned i = 0; i < stages; i++, p += 32) {
      const gx_tev_stage *stage = &state->stages[i];
      const bool texture = stage_reads_texture(stage);
      const bool raster = color_reads(&stage->color, GX_CC_RASC) ||
                          color_reads(&stage->color, GX_CC_RASA) ||
                          color_reads(&stage->alpha, GX_CA_RASA);

      uint8_t *q = put_combiner(p, &stage->color);
      q = put_combiner(q, &stage->alpha);
      if (texture) {
         /* 0xFF when texturing is disabled: the stage reads zero texels. */
         q[0] = slots[stage->texmap & (GX_TEXMAPS - 1u)];
         q[1] = stage->texcoord;
         q[2] = stage->texture_enabled;
         put_swap(q + 10, state, stage->tex_swap);
      }
      if (raster) {
         q[3] = stage->channel;
         put_swap(q + 6, state, stage->ras_swap);
      }
      if (color_reads(&stage->color, GX_CC_KONST)) {
         q[4] = stage->konst_color;
      }
      if (color_reads(&stage->alpha, GX_CA_KONST)) {
         q[5] = stage->konst_alpha;
      }
   }

   out->hash = gx_shader_hash(out->key, sizeof(out->key));
   return true;
}

bool
gx_shader_id_equal(const gx_shader_id *a, const gx_shader_id *b)
{
   return a && b && a->hash == b->hash && memcmp(a->key, b->key, sizeof(a->key)) == 0;
}
