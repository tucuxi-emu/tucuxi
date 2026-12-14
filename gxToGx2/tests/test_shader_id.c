/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Shader IDs from draw states. Combiner inputs use libogc's GX_CC_* and
 * GX_CA_* values: GX_MODULATE is colour (ZERO, TEXC, RASC, ZERO) =
 * (15, 8, 10, 15) and alpha (ZERO, TEXA, RASA, ZERO) = (7, 4, 5, 7);
 * GX_PASSCLR is colour (15, 15, 15, 10) and alpha (7, 7, 7, 5). */
#include "test.h"

#include <string.h>

#include "gx/shader_id.h"

static void
set_combiners(gx_tev_stage *stage, const uint8_t color[4], const uint8_t alpha[4])
{
   stage->color.a = color[0];
   stage->color.b = color[1];
   stage->color.c = color[2];
   stage->color.d = color[3];
   stage->alpha.a = alpha[0];
   stage->alpha.b = alpha[1];
   stage->alpha.c = alpha[2];
   stage->alpha.d = alpha[3];
}

static const uint8_t s_modulate_color[4] = { 15, 8, 10, 15 };
static const uint8_t s_modulate_alpha[4] = { 7, 4, 5, 7 };
static const uint8_t s_passclr_color[4] = { 15, 15, 15, 10 };
static const uint8_t s_passclr_alpha[4] = { 7, 7, 7, 5 };

/* The gx_libogc_textured state: one GX_MODULATE stage sampling map `map`
 * with texture coordinate 0 and colour channel 0, libogc's default swap
 * tables (identity in table 0), SRCALPHA blending and an always-pass alpha
 * test. */
static void
modulate_state(gx_draw_state *state, unsigned map)
{
   memset(state, 0, sizeof(*state));
   state->gen.tev_stages = 1;
   state->gen.texgens = 1;
   state->gen.color_channels = 1;
   state->texcoords = 1;
   state->texmaps = (uint8_t) (1u << map);
   set_combiners(&state->stages[0], s_modulate_color, s_modulate_alpha);
   state->stages[0].texture_enabled = true;
   state->stages[0].texmap = (uint8_t) map;
   for (unsigned t = 0; t < GX_TEV_SWAP_TABLES; t++) {
      for (unsigned c = 0; c < 4; c++) {
         state->swap_tables[t][c] = (uint8_t) c;
      }
   }
   state->maps[map].address = 0x00026EE0u;
   state->maps[map].width = 8;
   state->maps[map].height = 8;
   state->blend.blend = true;
   state->blend.source = 4;
   state->blend.destination = 5;
   state->alpha.comp0 = 7;
   state->alpha.comp1 = 7;
}

static bool
same_shader(const gx_draw_state *a, const gx_draw_state *b)
{
   gx_shader_id ia;
   gx_shader_id ib;
   GX_CHECK(gx_shader_id_from_state(a, &ia));
   GX_CHECK(gx_shader_id_from_state(b, &ib));
   return gx_shader_id_equal(&ia, &ib);
}

GX_TEST(shader_id_ignores_values_read_at_run_time)
{
   gx_draw_state a;
   gx_draw_state b;
   modulate_state(&a, 0);
   modulate_state(&b, 0);
   b.maps[0].address = 0x00123400u;
   b.maps[0].width = 64;
   b.maps[0].format = 9;
   b.tev_registers[1][0] = 255;
   b.tev_konst[0][3] = 128;
   b.alpha.ref0 = 77;
   b.blend.blend = false;
   b.depth.test = true;
   b.depth.func = 3;
   b.gen.cull_mode = 2;
   GX_CHECK(same_shader(&a, &b));

   gx_shader_id id;
   GX_CHECK(gx_shader_id_from_state(&a, &id));
   GX_CHECK(id.key[0] == GX_SHADER_ID_VERSION);
   GX_CHECK(id.key[1] == 1u);
   GX_CHECK(id.hash == gx_shader_hash(id.key, sizeof(id.key)));
}

GX_TEST(shader_id_changes_with_combiners_stages_and_alpha_test)
{
   gx_draw_state a;
   gx_draw_state b;
   modulate_state(&a, 0);

   modulate_state(&b, 0);
   b.stages[0].color.b = 9; /* TEXA instead of TEXC */
   GX_CHECK(!same_shader(&a, &b));

   modulate_state(&b, 0);
   b.stages[0].alpha.clamp = true;
   GX_CHECK(!same_shader(&a, &b));

   modulate_state(&b, 0);
   b.stages[0].color.scale = 1;
   GX_CHECK(!same_shader(&a, &b));

   modulate_state(&b, 0);
   b.gen.tev_stages = 2;
   GX_CHECK(!same_shader(&a, &b));

   modulate_state(&b, 0);
   b.alpha.comp0 = 4; /* GX_GREATER */
   GX_CHECK(!same_shader(&a, &b));

   modulate_state(&b, 0);
   b.texcoords = 2;
   GX_CHECK(!same_shader(&a, &b));
}

GX_TEST(shader_id_ignores_inactive_stages)
{
   gx_draw_state a;
   gx_draw_state b;
   modulate_state(&a, 0);
   modulate_state(&b, 0);
   set_combiners(&b.stages[1], s_passclr_color, s_passclr_alpha);
   b.stages[5].texmap = 3;
   b.stages[15].alpha.dest = 2;
   GX_CHECK(same_shader(&a, &b));
}

GX_TEST(shader_id_renumbers_texture_maps_by_first_use)
{
   /* The fixture's two draws: the same stage sampling map 0, then map 1. */
   gx_draw_state a;
   gx_draw_state b;
   modulate_state(&a, 0);
   modulate_state(&b, 1);
   GX_CHECK(same_shader(&a, &b));

   uint8_t slots[GX_TEXMAPS];
   GX_CHECK(gx_shader_texmap_slots(&b, slots) == 1u);
   GX_CHECK(slots[1] == 0u);
   GX_CHECK(slots[0] == 0xFFu);

   /* Two stages: one map twice is one sampler; two maps are two. */
   modulate_state(&a, 2);
   a.gen.tev_stages = 2;
   set_combiners(&a.stages[1], s_modulate_color, s_modulate_alpha);
   a.stages[1].texture_enabled = true;
   a.stages[1].texmap = 2;
   modulate_state(&b, 2);
   b.gen.tev_stages = 2;
   set_combiners(&b.stages[1], s_modulate_color, s_modulate_alpha);
   b.stages[1].texture_enabled = true;
   b.stages[1].texmap = 6;
   GX_CHECK(!same_shader(&a, &b));
   GX_CHECK(gx_shader_texmap_slots(&a, slots) == 1u);
   GX_CHECK(gx_shader_texmap_slots(&b, slots) == 2u);
   GX_CHECK(slots[2] == 0u && slots[6] == 1u);

   /* A stage with texturing disabled samples nothing. */
   b.stages[1].texture_enabled = false;
   GX_CHECK(gx_shader_texmap_slots(&b, slots) == 1u);
   GX_CHECK(slots[6] == 0xFFu);
}

GX_TEST(shader_id_drops_selections_no_input_reads)
{
   /* GX_PASSCLR reads neither the texture nor konst: the stage's texture map,
    * coordinate and swap, and its konst selections, do not matter. */
   gx_draw_state a;
   gx_draw_state b;
   modulate_state(&a, 0);
   set_combiners(&a.stages[0], s_passclr_color, s_passclr_alpha);
   modulate_state(&b, 3);
   set_combiners(&b.stages[0], s_passclr_color, s_passclr_alpha);
   b.stages[0].texcoord = 5;
   b.stages[0].tex_swap = 2;
   b.swap_tables[2][0] = 3;
   b.stages[0].konst_color = 12;
   b.stages[0].konst_alpha = 20;
   GX_CHECK(same_shader(&a, &b));

   /* ... but the raster channel does. */
   b.stages[0].channel = 1;
   GX_CHECK(!same_shader(&a, &b));

   /* A stage reading konst depends on its konst selection. */
   const uint8_t konst_color[4] = { 15, 15, 15, 14 };
   set_combiners(&a.stages[0], konst_color, s_passclr_alpha);
   modulate_state(&b, 0);
   set_combiners(&b.stages[0], konst_color, s_passclr_alpha);
   a.stages[0].konst_color = 12;
   b.stages[0].konst_color = 13;
   GX_CHECK(!same_shader(&a, &b));
   b.stages[0].konst_color = 12;
   b.stages[0].konst_alpha = 30; /* alpha does not read konst */
   GX_CHECK(same_shader(&a, &b));
}

GX_TEST(shader_id_compares_swap_tables_by_contents)
{
   gx_draw_state a;
   gx_draw_state b;
   modulate_state(&a, 0);
   modulate_state(&b, 0);
   /* Table 2 holds the same identity swap as table 0. */
   b.stages[0].tex_swap = 2;
   b.stages[0].ras_swap = 2;
   GX_CHECK(same_shader(&a, &b));

   /* Swapping red and blue in the table the texture uses changes the shader. */
   b.swap_tables[2][0] = 2;
   b.swap_tables[2][2] = 0;
   GX_CHECK(!same_shader(&a, &b));
}

GX_TEST(shader_id_rejects_null_and_compares_keys)
{
   gx_draw_state state;
   gx_shader_id a;
   gx_shader_id b;
   modulate_state(&state, 0);
   GX_CHECK(!gx_shader_id_from_state(NULL, &a));
   GX_CHECK(!gx_shader_id_from_state(&state, NULL));
   GX_CHECK(gx_shader_id_from_state(&state, &a));
   b = a;
   b.key[sizeof(b.key) - 1] ^= 1u; /* same hash, different key */
   GX_CHECK(!gx_shader_id_equal(&a, &b));
   GX_CHECK(!gx_shader_id_equal(&a, NULL));
   /* FNV-1a 64 reference value for "a". */
   GX_CHECK(gx_shader_hash((const uint8_t *) "a", 1) == 0xAF63DC4C8601EC8Cull);
}
