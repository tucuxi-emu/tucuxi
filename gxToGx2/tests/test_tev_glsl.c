/* SPDX-License-Identifier: GPL-2.0-or-later */
/* TEV to GLSL. Presets are encoded as libogc's GX_SetTevOp writes them
 * (stage 0 reads RASC/RASA, later stages CPREV/APREV; add, no bias, scale 1,
 * clamp, destination PREV). Expected expressions are written by hand from
 * Dolphin's PixelShaderGen templates, not from this generator.
 *
 * The golden files in tests/golden/ hold each preset's full shader, so any
 * change to the output shows up in review. Set GX_UPDATE_GOLDEN=1 to rewrite
 * them after an intended change. */
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gx/tev_glsl.h"

#ifndef GX_TEST_GOLDEN_DIR
#error "GX_TEST_GOLDEN_DIR must name tests/golden"
#endif

enum { CPREV = 0, TEXC = 8, TEXA = 9, RASC = 10, ONE = 12, KONST = 14, ZERO = 15 };
enum { APREV = 0, A_TEXA = 4, A_RASA = 5, A_KONST = 6, A_ZERO = 7 };
enum { MODULATE, DECAL, BLEND, REPLACE, PASSCLR };

static void
set_in(gx_tev_combiner *c, unsigned a, unsigned b, unsigned cc, unsigned d)
{
   c->a = (uint8_t) a;
   c->b = (uint8_t) b;
   c->c = (uint8_t) cc;
   c->d = (uint8_t) d;
   c->clamp = true;
}

/* GX_SetTevOp(stage, mode). */
static void
set_tev_op(gx_tev_stage *stage, unsigned index, unsigned mode)
{
   const unsigned color = index == 0 ? RASC : CPREV;
   const unsigned alpha = index == 0 ? A_RASA : APREV;
   memset(&stage->color, 0, sizeof(stage->color));
   memset(&stage->alpha, 0, sizeof(stage->alpha));
   switch (mode) {
   case MODULATE:
      set_in(&stage->color, ZERO, TEXC, color, ZERO);
      set_in(&stage->alpha, A_ZERO, A_TEXA, alpha, A_ZERO);
      break;
   case DECAL:
      set_in(&stage->color, color, TEXC, TEXA, ZERO);
      set_in(&stage->alpha, A_ZERO, A_ZERO, A_ZERO, alpha);
      break;
   case BLEND:
      set_in(&stage->color, color, ONE, TEXC, ZERO);
      set_in(&stage->alpha, A_ZERO, A_TEXA, alpha, A_ZERO);
      break;
   case REPLACE:
      set_in(&stage->color, ZERO, ZERO, ZERO, TEXC);
      set_in(&stage->alpha, A_ZERO, A_ZERO, A_ZERO, A_TEXA);
      break;
   default:
      set_in(&stage->color, ZERO, ZERO, ZERO, color);
      set_in(&stage->alpha, A_ZERO, A_ZERO, A_ZERO, alpha);
      break;
   }
}

/* One texgen, one colour channel, identity swaps, always-pass alpha test,
 * and `stages` stages sampling map 0 with coordinate 0. */
static void
base_state(gx_draw_state *state, unsigned stages)
{
   memset(state, 0, sizeof(*state));
   state->gen.tev_stages = (uint8_t) stages;
   state->gen.texgens = 1;
   state->gen.color_channels = 1;
   state->texcoords = 1;
   state->texmaps = 1;
   for (unsigned t = 0; t < GX_TEV_SWAP_TABLES; t++) {
      for (unsigned c = 0; c < 4; c++) {
         state->swap_tables[t][c] = (uint8_t) c;
      }
   }
   state->alpha.comp0 = 7;
   state->alpha.comp1 = 7;
   for (unsigned i = 0; i < stages; i++) {
      state->stages[i].texture_enabled = true;
   }
}

static char s_glsl[16384];

static const char *
pixel(const gx_draw_state *state)
{
   gx_shader_id id;
   size_t length = 0;
   GX_CHECK(gx_shader_id_from_state(state, &id));
   GX_CHECK(gx_tev_pixel_glsl(&id, s_glsl, sizeof(s_glsl), &length));
   GX_CHECK(length == strlen(s_glsl));
   return s_glsl;
}

static bool
contains(const char *text, const char *needle)
{
   return strstr(text, needle) != NULL;
}

/* Compare with (or, with GX_UPDATE_GOLDEN=1, write) tests/golden/<name>. */
static void
check_golden(const char *name, const char *text)
{
   char path[512];
   snprintf(path, sizeof(path), "%s/%s", GX_TEST_GOLDEN_DIR, name);
   if (getenv("GX_UPDATE_GOLDEN")) {
      FILE *file = fopen(path, "wb");
      GX_CHECK(file != NULL);
      if (file) {
         fputs(text, file);
         fclose(file);
      }
      return;
   }
   static char expected[16384];
   FILE *file = fopen(path, "rb");
   GX_CHECK(file != NULL);
   if (!file) {
      return;
   }
   const size_t n = fread(expected, 1, sizeof(expected) - 1, file);
   fclose(file);
   expected[n] = '\0';
   GX_CHECK(strcmp(expected, text) == 0);
}

/* Dolphin's regular stage, scale 1, add, no bias, written out by hand in
 * floats: a shift right by 8 is a multiplication and a floor. */
static const char s_add_rgb[] =
   "(tevin_d.rgb) + floor(((tevin_a.rgb * 256.0 + (tevin_b.rgb - tevin_a.rgb) * "
   "widen(tevin_c.rgb)) + 128.0) * 0.00390625)";

GX_TEST(tev_glsl_modulate_is_texture_times_raster)
{
   gx_draw_state state;
   base_state(&state, 1);
   set_tev_op(&state.stages[0], 0, MODULATE);
   const char *glsl = pixel(&state);

   GX_CHECK(contains(glsl, "#version 450\n"));
   GX_CHECK(contains(glsl, "layout(std140, binding = 1) uniform TevState"));
   GX_CHECK(contains(glsl, "layout(binding = 0) uniform sampler2D tex0;"));
   GX_CHECK(contains(glsl, "layout(location = 2) in vec3 coord0;"));
   GX_CHECK(contains(glsl, "rastemp = round(color0 * 255.0).rgba;"));
   GX_CHECK(contains(glsl, "textemp = round(255.0 * texture(tex0, coord0.z == 0.0 ? "
                           "coord0.xy : coord0.xy / coord0.z)).rgba;"));
   /* Texture and raster colours have 8 bits already: nothing to mask. */
   GX_CHECK(contains(glsl, "tevin_a.rgb = vec3(0.0);") && contains(glsl, "tevin_a.a = 0.0;"));
   GX_CHECK(contains(glsl, "tevin_b.rgb = textemp.rgb;") && contains(glsl, "tevin_b.a = textemp.a;"));
   GX_CHECK(contains(glsl, "tevin_c.rgb = rastemp.rgb;") && contains(glsl, "tevin_c.a = rastemp.a;"));
   GX_CHECK(contains(glsl, "tevin_d = vec4(vec3(0.0), 0.0);"));
   /* a is zero, so only b * c is left. */
   GX_CHECK(contains(glsl, "prev.rgb = clamp((tevin_d.rgb) + floor((tevin_b.rgb * widen(tevin_c.rgb)"
                           " + 128.0) * 0.00390625), 0.0, 255.0);"));
   /* Destination PREV: nothing to copy; always-pass alpha test: no discard. */
   GX_CHECK(!contains(glsl, "prev.rgb = c0.rgb;") && !contains(glsl, "prev.rgb = c1.rgb;") &&
            !contains(glsl, "prev.rgb = c2.rgb;"));
   GX_CHECK(!contains(glsl, "discard"));
   GX_CHECK(contains(glsl, "if (prev.a == 1.0) {\n      prev.a = 0.0;\n   }"));
   GX_CHECK(contains(glsl, "frag_color = prev / 255.0;"));
   check_golden("tev_modulate.frag", glsl);
}

GX_TEST(tev_glsl_writes_every_tev_op_preset)
{
   static const char *const names[5] = {
      "tev_modulate.frag", "tev_decal.frag", "tev_blend.frag", "tev_replace.frag",
      "tev_passclr.frag",
   };
   for (unsigned mode = 0; mode < 5; mode++) {
      gx_draw_state state;
      base_state(&state, 1);
      set_tev_op(&state.stages[0], 0, mode);
      const char *glsl = pixel(&state);
      check_golden(names[mode], glsl);
   }

   gx_draw_state state;
   base_state(&state, 1);
   set_tev_op(&state.stages[0], 0, DECAL);
   const char *glsl = pixel(&state);
   GX_CHECK(contains(glsl, "tevin_a.rgb = rastemp.rgb;"));
   GX_CHECK(contains(glsl, "tevin_c.rgb = textemp.aaa;"));
   GX_CHECK(contains(glsl, "tevin_d = vec4(vec3(0.0), rastemp.a);"));
   char line[512];
   snprintf(line, sizeof(line), "prev.rgb = clamp(%s, 0.0, 255.0);", s_add_rgb);
   GX_CHECK(contains(glsl, line));
   /* Alpha passes d on: nothing to mix in. */
   GX_CHECK(contains(glsl, "prev.a = clamp((tevin_d.a), 0.0, 255.0);"));

   base_state(&state, 1);
   set_tev_op(&state.stages[0], 0, BLEND);
   glsl = pixel(&state);
   GX_CHECK(contains(glsl, "tevin_b.rgb = vec3(255.0);"));

   /* PASSCLR reads no texture: no sampler, no sample. */
   base_state(&state, 1);
   set_tev_op(&state.stages[0], 0, PASSCLR);
   glsl = pixel(&state);
   GX_CHECK(!contains(glsl, "sampler2D"));
   GX_CHECK(contains(glsl, "tevin_d = vec4(rastemp.rgb, rastemp.a);"));
}

GX_TEST(tev_glsl_chains_two_stages_through_prev)
{
   /* MODULATE then BLEND: stage 1 reads CPREV/APREV, as libogc sets it. */
   gx_draw_state state;
   base_state(&state, 2);
   set_tev_op(&state.stages[0], 0, MODULATE);
   set_tev_op(&state.stages[1], 1, BLEND);
   state.stages[1].texmap = 1;
   state.texmaps = 3;
   const char *glsl = pixel(&state);
   GX_CHECK(contains(glsl, "// stage 0\n"));
   GX_CHECK(contains(glsl, "// stage 1\n"));
   GX_CHECK(contains(glsl, "uniform sampler2D tex1;"));
   GX_CHECK(contains(glsl, "texture(tex1, coord0.z == 0.0 ? coord0.xy : coord0.xy / coord0.z)"));
   /* Stage 0 clamps to 8 bits, so stage 1 has nothing to mask. */
   GX_CHECK(contains(glsl, "tevin_a.rgb = prev.rgb;") && contains(glsl, "tevin_c.a = prev.a;"));
   GX_CHECK(!contains(glsl, "= low8("));
   check_golden("tev_modulate_blend.frag", glsl);
}

GX_TEST(tev_glsl_applies_bias_scale_op_clamp_and_destination)
{
   gx_draw_state state;
   base_state(&state, 1);
   set_tev_op(&state.stages[0], 0, MODULATE);
   gx_tev_combiner *c = &state.stages[0].color;
   c->bias = 1;      /* +0.5 */
   c->subtract = true;
   c->scale = 1;     /* x2 */
   c->clamp = false;
   c->dest = 2;      /* REG1 */
   const char *glsl = pixel(&state);
   GX_CHECK(contains(glsl,
                     "c1.rgb = clamp((tevin_d.rgb + 128.0) * 2.0 - floor((tevin_b.rgb * "
                     "widen(tevin_c.rgb) * 2.0 + 127.0) * 0.00390625), -1024.0, 1023.0);"));
   /* The last stage's colour lands in c1, but is output through prev. */
   GX_CHECK(contains(glsl, "prev.rgb = c1.rgb;"));
   /* It was not clamped to 8 bits, so the output is masked; alpha was. */
   GX_CHECK(contains(glsl, "prev.rgb = low8(prev.rgb);") && !contains(glsl, "prev.a = low8"));

   /* Divide by 2: shift right afterwards, no rounding bias. */
   c->bias = 2; /* -0.5 */
   c->subtract = false;
   c->scale = 3;
   c->dest = 0;
   glsl = pixel(&state);
   GX_CHECK(contains(glsl, "floor(((tevin_d.rgb - 128.0) + floor((tevin_b.rgb * "
                           "widen(tevin_c.rgb)) * 0.00390625)) * 0.5)"));

   /* A factor of zero leaves a, without a multiplication. */
   base_state(&state, 1);
   set_in(&state.stages[0].color, RASC, TEXC, ZERO, KONST);
   state.stages[0].color.scale = 2;
   glsl = pixel(&state);
   GX_CHECK(contains(glsl, "prev.rgb = clamp((tevin_d.rgb) * 4.0 + tevin_a.rgb * 4.0, 0.0, 255.0);"));
}

GX_TEST(tev_glsl_masks_only_what_can_leave_8_bits)
{
   enum { C0 = 2, A0 = 3, A_C0 = 1 };
   gx_draw_state state;
   base_state(&state, 3);
   /* A register as the program set it can be -1024 to 1023. */
   set_in(&state.stages[0].color, C0, TEXC, RASC, ZERO);
   set_in(&state.stages[0].alpha, A_C0, A_TEXA, A_RASA, A_ZERO);
   state.stages[0].color.dest = 1;
   state.stages[0].alpha.dest = 1;
   /* Clamped, it has 8 bits; without the clamp it may not. */
   set_in(&state.stages[1].color, TEXC, C0, RASC, ZERO);
   set_in(&state.stages[1].alpha, A_TEXA, A_C0, A_RASA, A_ZERO);
   state.stages[1].color.dest = 1;
   state.stages[1].alpha.dest = 1;
   state.stages[1].alpha.clamp = false;
   set_in(&state.stages[2].color, TEXC, RASC, A0, ZERO);
   set_in(&state.stages[2].alpha, A_TEXA, A_RASA, A_KONST, A_ZERO);
   state.stages[2].konst_alpha = 0x1D; /* a register again: GX_TEV_KASEL_K1_A */
   const char *glsl = pixel(&state);
   GX_CHECK(contains(glsl, "tevin_a.rgb = low8(c0.rgb);") && contains(glsl, "tevin_a.a = low8(c0.a);"));
   GX_CHECK(contains(glsl, "tevin_b.rgb = c0.rgb;") && contains(glsl, "tevin_b.a = c0.a;"));
   GX_CHECK(contains(glsl, "tevin_c.rgb = low8(c0.aaa);"));
   GX_CHECK(contains(glsl, "tevin_c.a = low8(konsttemp.a);"));
}

GX_TEST(tev_glsl_writes_compare_stages)
{
   gx_draw_state state;
   base_state(&state, 1);
   set_tev_op(&state.stages[0], 0, MODULATE);
   /* Colour: GX_TEV_COMP_RGB8_EQ (bias 3, scale 3, op 1). Alpha: A8_GT. */
   state.stages[0].color.bias = 3;
   state.stages[0].color.scale = 3;
   state.stages[0].color.subtract = true;
   state.stages[0].alpha.bias = 3;
   state.stages[0].alpha.scale = 3;
   const char *glsl = pixel(&state);
   GX_CHECK(contains(glsl, "tevin_d.rgb + ((vec3(1.0) - sign(abs(tevin_a.rgb - tevin_b.rgb))) "
                           "* tevin_c.rgb)"));
   GX_CHECK(contains(glsl, "tevin_d.a + ((tevin_a.a > tevin_b.a) ? tevin_c.a : 0.0)"));
   check_golden("tev_compare.frag", glsl);
}

GX_TEST(tev_glsl_reads_konst_and_swaps)
{
   gx_draw_state state;
   base_state(&state, 1);
   /* Colour d = KONST (K2 green to all), alpha d = KONST 3/8. */
   set_in(&state.stages[0].color, ZERO, ZERO, ZERO, KONST);
   set_in(&state.stages[0].alpha, A_ZERO, A_ZERO, A_ZERO, A_KONST);
   state.stages[0].konst_color = 0x16; /* GX_TEV_KCSEL_K2_G */
   state.stages[0].konst_alpha = 0x05; /* GX_TEV_KASEL_3_8 */
   const char *glsl = pixel(&state);
   GX_CHECK(contains(glsl, "konsttemp = vec4(tev_konst[2].ggg, 96.0);"));

   state.stages[0].konst_color = 0x02; /* GX_TEV_KCSEL_3_4 */
   state.stages[0].konst_alpha = 0x1D; /* GX_TEV_KASEL_K1_A */
   glsl = pixel(&state);
   GX_CHECK(contains(glsl, "konsttemp = vec4(vec3(191.0), tev_konst[1].a);"));

   /* MODULATE with texture swap table 1 = BGRA. */
   base_state(&state, 1);
   set_tev_op(&state.stages[0], 0, MODULATE);
   state.stages[0].tex_swap = 1;
   state.swap_tables[1][0] = 2;
   state.swap_tables[1][2] = 0;
   glsl = pixel(&state);
   GX_CHECK(contains(glsl, "coord0.z == 0.0 ? coord0.xy : coord0.xy / coord0.z)).bgra;"));
   GX_CHECK(contains(glsl, "rastemp = round(color0 * 255.0).rgba;"));
}

GX_TEST(tev_glsl_writes_the_alpha_test)
{
   gx_draw_state state;
   base_state(&state, 1);
   set_tev_op(&state.stages[0], 0, MODULATE);
   state.alpha.comp0 = 6; /* GX_GEQUAL */
   state.alpha.comp1 = 3; /* GX_LEQUAL */
   state.alpha.logic = 0; /* AND */
   const char *glsl = pixel(&state);
   GX_CHECK(contains(glsl, "if (!((prev.a >= tev_alpha_ref.x) && (prev.a <= tev_alpha_ref.y))) {\n"
                           "      discard;\n   }"));
   /* The test reads the raw alpha: an alpha of 1 must pass GEQUAL 1 before
    * the blending remap turns it into 0. */
   const char *discard = strstr(glsl, "discard");
   const char *remap = strstr(glsl, "prev.a == 1.0");
   GX_CHECK(discard && remap && discard < remap);
   /* ALWAYS or anything passes: no test. */
   state.alpha.comp0 = 7;
   state.alpha.logic = 1;
   GX_CHECK(!contains(pixel(&state), "discard"));
   /* ALWAYS xor ALWAYS always fails: the test stays. */
   state.alpha.comp1 = 7;
   state.alpha.logic = 2;
   GX_CHECK(contains(pixel(&state), "((true) != (true))"));
}

GX_TEST(tev_glsl_uses_coordinate_zero_for_an_unused_texgen)
{
   gx_draw_state state;
   base_state(&state, 1);
   set_tev_op(&state.stages[0], 0, MODULATE);
   state.texcoords = 2;
   state.stages[0].texcoord = 3; /* No texgen 3 was enabled. */
   const char *glsl = pixel(&state);
   GX_CHECK(contains(glsl, "texture(tex0, coord0.z == 0.0 ? coord0.xy : coord0.xy / coord0.z)"));
   GX_CHECK(!contains(glsl, "texture(tex0, coord1"));
}

GX_TEST(tev_glsl_handles_untextured_stages_and_limits)
{
   /* No texgens: a stage that reads TEXC but cannot sample reads zero. */
   gx_draw_state state;
   base_state(&state, 1);
   state.texcoords = 0;
   set_tev_op(&state.stages[0], 0, MODULATE);
   const char *glsl = pixel(&state);
   GX_CHECK(contains(glsl, "textemp = vec4(0.0);"));
   GX_CHECK(!contains(glsl, "sampler2D"));
   /* Texturing off with coordinates generated: 255, as on hardware. */
   base_state(&state, 1);
   set_tev_op(&state.stages[0], 0, MODULATE);
   state.stages[0].texture_enabled = false;
   GX_CHECK(contains(pixel(&state), "textemp = vec4(255.0);"));

   /* Sixteen stages fit in 16 KB. */
   base_state(&state, 16);
   for (unsigned i = 0; i < 16; i++) {
      set_tev_op(&state.stages[i], i, i % 2 ? BLEND : MODULATE);
      state.stages[i].texmap = (uint8_t) (i % 8);
   }
   GX_CHECK(strlen(pixel(&state)) < sizeof(s_glsl));

   gx_shader_id id;
   GX_CHECK(gx_shader_id_from_state(&state, &id));
   GX_CHECK(!gx_tev_pixel_glsl(&id, s_glsl, 100, NULL));
   id.key[0] = GX_SHADER_ID_VERSION + 1u;
   GX_CHECK(!gx_tev_pixel_glsl(&id, s_glsl, sizeof(s_glsl), NULL));
   GX_CHECK(!gx_tev_pixel_glsl(NULL, s_glsl, sizeof(s_glsl), NULL));
}

GX_TEST(tev_glsl_vertex_shader_matches_the_pixel_varyings)
{
   size_t length = 0;
   GX_CHECK(gx_tev_vertex_glsl(2, s_glsl, sizeof(s_glsl), &length));
   GX_CHECK(contains(s_glsl, "layout(location = 0) in vec4 in_position;"));
   GX_CHECK(contains(s_glsl, "layout(location = 2) in vec4 in_color1;"));
   GX_CHECK(contains(s_glsl, "layout(location = 4) in vec3 in_coord1;"));
   GX_CHECK(contains(s_glsl, "layout(location = 0) out vec4 color0;"));
   GX_CHECK(contains(s_glsl, "layout(location = 1) out vec4 color1;"));
   GX_CHECK(contains(s_glsl, "layout(location = 3) out vec3 coord1;"));
   GX_CHECK(contains(s_glsl, "gl_Position = in_position;"));
   check_golden("tev_vertex_2.vert", s_glsl);
   GX_CHECK(!gx_tev_vertex_glsl(9, s_glsl, sizeof(s_glsl), &length));
}

GX_TEST(tev_glsl_uniforms_come_from_the_draw_state)
{
   gx_draw_state state;
   base_state(&state, 1);
   state.tev_registers[0][3] = 255;
   state.tev_registers[2][0] = -1024;
   state.tev_konst[3][1] = 64;
   state.alpha.ref0 = 10;
   state.alpha.ref1 = 200;
   gx_tev_uniforms u;
   gx_tev_uniforms_from_state(&state, &u);
   GX_CHECK(sizeof(u) == GX_TEV_UNIFORM_BYTES); /* sixteen std140 vectors */
   GX_CHECK(u.registers[0][3] == 255);
   GX_CHECK(u.registers[2][0] == -1024);
   GX_CHECK(u.konst[3][1] == 64);
   GX_CHECK(u.alpha_ref[0] == 10 && u.alpha_ref[1] == 200 && u.alpha_ref[2] == 0);
}

/* The GPU reads uniform blocks as little-endian words whatever the CPU is, so
 * the bytes are fixed here rather than compared through an int32_t. */
GX_TEST(tev_glsl_uniform_block_is_little_endian)
{
   gx_tev_uniforms u;
   memset(&u, 0, sizeof(u));
   u.registers[0][0] = 255.0f;
   u.registers[1][2] = -1024.0f;
   u.konst[0][3] = 1.0f;
   u.alpha_ref[0] = 127.0f;
   u.alpha_ref[1] = 200.0f;
   u.fog_color[0] = 0x01020304;
   uint8_t block[GX_TEV_UNIFORM_BYTES];
   memset(block, 0xAA, sizeof(block));
   gx_tev_uniforms_write(&u, block);

   static const uint8_t first[4] = { 0x00, 0x00, 0x7F, 0x43 }; /* IEEE 754 */
   static const uint8_t negative[4] = { 0x00, 0x00, 0x80, 0xC4 };
   static const uint8_t konst[4] = { 0x00, 0x00, 0x80, 0x3F };
   static const uint8_t refs[16] = { 0, 0, 0xFE, 0x42, 0, 0, 0x48, 0x43 };
   static const uint8_t whole[4] = { 0x04, 0x03, 0x02, 0x01 };
   GX_CHECK(sizeof(u) == sizeof(block));
   GX_CHECK(memcmp(block, first, 4) == 0);
   GX_CHECK(memcmp(block + 16 + 8, negative, 4) == 0);
   GX_CHECK(memcmp(block + 64 + 12, konst, 4) == 0);
   GX_CHECK(memcmp(block + 128, refs, 16) == 0);
   GX_CHECK(memcmp(block + 144, whole, 4) == 0);
}

/* 0x3F800000 is 1.0f: a register holds the upper 20 bits. */
static uint32_t
fog_bits(float value)
{
   uint32_t bits;
   memcpy(&bits, &value, sizeof(bits));
   return bits >> 12;
}

GX_TEST(tev_glsl_fog_uniforms_come_from_the_registers)
{
   gx_draw_state state;
   base_state(&state, 1);
   gx_tev_uniforms u;
   state.fog.a = fog_bits(1.5f);
   state.fog.b_magnitude = 0x412345u;
   state.fog.b_shift = 3;
   state.fog.c = 2u << 21 | fog_bits(0.25f);
   state.fog.color = 0x102030u;
   gx_tev_uniforms_from_state(&state, &u);
   GX_CHECK(u.fog[0] == 1.5f && u.fog[1] == 0.25f);
   GX_CHECK(u.depth[1] == 0x412345 && u.fog_color[3] == 3);
   GX_CHECK(u.fog_color[0] == 0x10 && u.fog_color[1] == 0x20 && u.fog_color[2] == 0x30);
   GX_CHECK(u.fog_range[0][0] == 0.0f);
   /* Factors 1.5 at 32 pixels and 2.5 at 64, the centre at 320. */
   state.fog.range[0] = 1u << 10 | (320u + 342u);
   state.fog.range[1] = 0x280u << 12 | 0x180u;
   for (unsigned i = 2; i < 6; i++) {
      state.fog.range[i] = 0x280u << 12 | 0x280u;
   }
   gx_tev_uniforms_from_state(&state, &u);
   GX_CHECK(u.fog[2] == 320.0f);
   GX_CHECK(u.fog_range[0][0] == 0.5f && u.fog_range[0][1] == 1.0f);
   GX_CHECK(u.fog_range[0][2] == 0.0f && u.fog_range[2][1] == 0.0f);
   /* Both infinite: all fog without signs, none with one. */
   state.fog.a = 0x7F800u;
   state.fog.c = 2u << 21 | 0x7F800u;
   gx_tev_uniforms_from_state(&state, &u);
   GX_CHECK(u.fog[0] == 0.0f && u.fog[1] <= -1.0f);
   state.fog.c |= 1u << 19;
   gx_tev_uniforms_from_state(&state, &u);
   GX_CHECK(u.fog[0] == 0.0f && u.fog[1] >= 1.0f);
}

GX_TEST(tev_glsl_writes_fog_after_the_alpha_test)
{
   gx_draw_state state;
   base_state(&state, 1);
   set_tev_op(&state.stages[0], 0, PASSCLR);
   state.alpha.comp0 = 4;
   state.alpha.comp1 = 7;
   state.fog.c = 2u << 21;
   pixel(&state);
   GX_CHECK(contains(s_glsl, "vec4 tev_fog_range[3];"));
   GX_CHECK(contains(s_glsl, "tev_depth.y - (depth >> tev_fog_color.a)"));
   GX_CHECK(!contains(s_glsl, "exp2") && !contains(s_glsl, "column"));
   GX_CHECK(!contains(s_glsl, "gl_FragDepth"));
   GX_CHECK(strstr(s_glsl, "discard") < strstr(s_glsl, "float mixed"));
   state.fog.c = 5u << 21 | 1u << 20;
   state.fog.range[0] = 1u << 10;
   pixel(&state);
   GX_CHECK(contains(s_glsl, "tev_fog.x * float(depth)"));
   GX_CHECK(contains(s_glsl, "1.0 - exp2(-8.0 * fog * fog)") && contains(s_glsl, "column"));
}

GX_TEST(tev_glsl_takes_depth_from_the_last_texture)
{
   gx_draw_state state;
   base_state(&state, 2);
   state.texcoords = 1;
   /* The second stage has a texture that no combiner reads. */
   set_tev_op(&state.stages[0], 0, PASSCLR);
   set_tev_op(&state.stages[1], 1, PASSCLR);
   state.stages[1].texture_enabled = true;
   state.stages[1].texmap = 3;
   uint8_t slots[GX_TEXMAPS];
   GX_CHECK(gx_shader_texmap_slots(&state, slots) == 0u);
   state.z_texture.op = 2;
   state.z_texture.type = 2;
   state.z_texture.depth = true;
   state.z_texture.bias = 7;
   GX_CHECK(gx_shader_texmap_slots(&state, slots) == 1u && slots[3] == 0u);
   pixel(&state);
   GX_CHECK(contains(s_glsl, "ztexture = ivec4(textemp);"));
   GX_CHECK(contains(s_glsl, "depth = (ztexture.r"));
   GX_CHECK(contains(s_glsl, "gl_FragDepth"));
   gx_tev_uniforms u;
   gx_tev_uniforms_from_state(&state, &u);
   GX_CHECK(u.z_texture[0] == 65536 && u.z_texture[1] == 256 && u.z_texture[2] == 1);
   GX_CHECK(u.depth[0] == 7);
   state.z_texture.op = 1;
   state.z_texture.depth = false;
   pixel(&state);
   GX_CHECK(contains(s_glsl, "depth = (depth + ztexture.r"));
   GX_CHECK(!contains(s_glsl, "gl_FragDepth"));
}
