/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "shader_bench.h"

#include "gx/tev_glsl.h"

#include <stdio.h>
#include <string.h>

/* Probes are marked in key byte 7 (zero in every real shader ID), so they
 * can never collide with a draw's shader. */
#define PROBE_MARK 0xB0u

static const unsigned s_stages[SHADER_BENCH_SIZES] = { 1, 2, 4, 8 };

unsigned
shader_bench_stages(unsigned n)
{
   return s_stages[n % SHADER_BENCH_SIZES];
}

/* libogc GX_CC_* / GX_CA_* selectors used below. */
enum {
   CC_CPREV = 0, CC_C0 = 2, CC_TEXC = 8, CC_TEXA = 9, CC_RASC = 10, CC_RASA = 11,
   CC_ONE = 12, CC_HALF = 13, CC_KONST = 14, CC_ZERO = 15,
   CA_APREV = 0, CA_A0 = 1, CA_TEXA = 4, CA_RASA = 5, CA_KONST = 6, CA_ZERO = 7
};

static void
combiner(gx_tev_combiner *c, unsigned a, unsigned b, unsigned d, unsigned e)
{
   c->a = (uint8_t) a;
   c->b = (uint8_t) b;
   c->c = (uint8_t) d;
   c->d = (uint8_t) e;
   c->clamp = true;
}

/* A chain of `stages` textured stages: stage 0 is GX_MODULATE, each later
 * stage blends the previous result towards its texture by the rasterized
 * colour, texture alpha or a konst colour. The variant changes stage 0's
 * scale and bias so the three variants are different shaders. */
static void
preset_state(gx_draw_state *state, unsigned stages, unsigned variant)
{
   memset(state, 0, sizeof(*state));
   const unsigned coords = stages < GX_FRAME_TEXCOORDS ? stages : GX_FRAME_TEXCOORDS;
   state->gen.tev_stages = (uint8_t) stages;
   state->gen.texgens = (uint8_t) coords;
   state->gen.color_channels = 1;
   state->texcoords = (uint8_t) coords;
   for (unsigned t = 0; t < GX_TEV_SWAP_TABLES; t++) {
      for (unsigned c = 0; c < 4; c++) {
         state->swap_tables[t][c] = (uint8_t) c;
      }
   }
   state->alpha.comp0 = 7;
   state->alpha.comp1 = 7;
   for (unsigned i = 0; i < stages; i++) {
      gx_tev_stage *stage = &state->stages[i];
      stage->texture_enabled = true;
      stage->texmap = (uint8_t) (i % GX_TEXMAPS);
      stage->texcoord = (uint8_t) (i % coords);
      if (i == 0) {
         combiner(&stage->color, CC_ZERO, CC_TEXC, CC_RASC, CC_ZERO);
         combiner(&stage->alpha, CA_ZERO, CA_TEXA, CA_RASA, CA_ZERO);
         stage->color.scale = (uint8_t) (variant == 1 ? 1 : 0);
         stage->color.bias = (uint8_t) (variant == 2 ? 1 : 0);
      } else {
         static const unsigned blend[3] = { CC_RASC, CC_TEXA, CC_KONST };
         combiner(&stage->color, CC_CPREV, CC_TEXC, blend[i % 3], CC_ZERO);
         combiner(&stage->alpha, CA_APREV, CA_TEXA, i % 2 ? CA_KONST : CA_RASA, CA_ZERO);
         stage->konst_color = (uint8_t) (12 + (i & 3)); /* GX_TEV_KCSEL_K0.. */
         stage->konst_alpha = (uint8_t) (28 + (i & 3)); /* GX_TEV_KASEL_K0_A.. */
      }
   }
}

/* GX_SetTevOp(stage, mode) as libogc writes it: stage 0 reads the raster
 * colour, later stages the previous result. */
enum { MODE_MODULATE, MODE_DECAL, MODE_BLEND, MODE_REPLACE, MODE_PASSCLR };

static void
tev_op(gx_tev_stage *stage, unsigned index, unsigned mode)
{
   const unsigned color = index == 0 ? CC_RASC : CC_CPREV;
   const unsigned alpha = index == 0 ? CA_RASA : CA_APREV;
   memset(&stage->color, 0, sizeof(stage->color));
   memset(&stage->alpha, 0, sizeof(stage->alpha));
   switch (mode) {
   case MODE_MODULATE:
      combiner(&stage->color, CC_ZERO, CC_TEXC, color, CC_ZERO);
      combiner(&stage->alpha, CA_ZERO, CA_TEXA, alpha, CA_ZERO);
      break;
   case MODE_DECAL:
      combiner(&stage->color, color, CC_TEXC, CC_TEXA, CC_ZERO);
      combiner(&stage->alpha, CA_ZERO, CA_ZERO, CA_ZERO, alpha);
      break;
   case MODE_BLEND:
      combiner(&stage->color, color, CC_ONE, CC_TEXC, CC_ZERO);
      combiner(&stage->alpha, CA_ZERO, CA_TEXA, alpha, CA_ZERO);
      break;
   case MODE_REPLACE:
      combiner(&stage->color, CC_ZERO, CC_ZERO, CC_ZERO, CC_TEXC);
      combiner(&stage->alpha, CA_ZERO, CA_ZERO, CA_ZERO, CA_TEXA);
      break;
   default:
      combiner(&stage->color, CC_ZERO, CC_ZERO, CC_ZERO, color);
      combiner(&stage->alpha, CA_ZERO, CA_ZERO, CA_ZERO, alpha);
      break;
   }
}

/* The five presets alone, then four common two-stage pairs. */
static const uint8_t s_presets[SHADER_BENCH_PRESETS][2] = {
   { MODE_MODULATE, 0xFF }, { MODE_DECAL, 0xFF },   { MODE_BLEND, 0xFF },
   { MODE_REPLACE, 0xFF },  { MODE_PASSCLR, 0xFF }, { MODE_MODULATE, MODE_BLEND },
   { MODE_MODULATE, MODE_DECAL }, { MODE_REPLACE, MODE_MODULATE },
   { MODE_PASSCLR, MODE_MODULATE },
};

static void
tev_preset_state(gx_draw_state *state, const uint8_t modes[2])
{
   const unsigned stages = modes[1] == 0xFF ? 1u : 2u;
   preset_state(state, stages, 0);
   for (unsigned i = 0; i < stages; i++) {
      tev_op(&state->stages[i], i, modes[i]);
   }
}

static void
probe_id(gx_shader_id *id, unsigned probe)
{
   memset(id, 0, sizeof(*id));
   id->key[0] = GX_SHADER_ID_VERSION;
   id->key[7] = (uint8_t) (PROBE_MARK + probe);
   id->hash = gx_shader_hash(id->key, sizeof(id->key));
}

unsigned
shader_bench_queue(gx_shader_cache *cache)
{
   /* Count table entries, not requests: equal setups share one shader (the
    * MODULATE preset is also the first 1-stage chain). */
   const uint32_t before = cache->count;
   unsigned queued = 0;
   for (unsigned probe = 0; probe < SHADER_BENCH_PROBES; probe++) {
      gx_shader_id id;
      probe_id(&id, probe);
      queued += gx_shader_cache_request(cache, &id, GX_SHADER_SOURCE_PRESET) != NULL;
   }
   for (unsigned p = 0; p < SHADER_BENCH_PRESETS; p++) {
      gx_draw_state state;
      gx_shader_id id;
      tev_preset_state(&state, s_presets[p]);
      gx_shader_id_from_state(&state, &id);
      queued += gx_shader_cache_request(cache, &id, GX_SHADER_SOURCE_PRESET) != NULL;
   }
   /* The measured sizes first, then every other stage count up to 16: about
    * a second of continuous compiling, to load the main core. */
   for (unsigned pass = 0; pass < 2; pass++) {
      for (unsigned stages = 1; stages <= GX_TEV_STAGES; stages++) {
         bool measured = false;
         for (unsigned size = 0; size < SHADER_BENCH_SIZES; size++) {
            measured |= s_stages[size] == stages;
         }
         if (measured != (pass == 0)) {
            continue;
         }
         for (unsigned variant = 0; variant < SHADER_BENCH_VARIANTS; variant++) {
            gx_draw_state state;
            gx_shader_id id;
            preset_state(&state, stages, variant);
            gx_shader_id_from_state(&state, &id);
            queued += gx_shader_cache_request(cache, &id, GX_SHADER_SOURCE_PRESET) != NULL;
         }
      }
   }
   (void) queued;
   return cache->count - before;
}

bool
shader_bench_kind(const gx_shader_id *id, int *probe, unsigned *stages)
{
   *probe = -1;
   *stages = 0;
   if (id->key[7] >= PROBE_MARK && id->key[7] < PROBE_MARK + SHADER_BENCH_PROBES) {
      *probe = id->key[7] - PROBE_MARK;
      return true;
   }
   *stages = id->key[1];
   return *stages >= 1 && *stages <= GX_TEV_STAGES;
}

bool
shader_bench_source(void *ctx, const gx_shader_id *id, char *source, size_t size)
{
   (void) ctx;
   int probe;
   unsigned stages;
   if (!shader_bench_kind(id, &probe, &stages)) {
      return false;
   }
   if (probe == 0) {
      return snprintf(source, size,
                      "#version 330 core\n"
                      "in vec4 color0;\n"
                      "layout(location = 0) out vec4 fragColor;\n"
                      "void main() { fragColor = color0; }\n") < (int) size;
   }
   if (probe == 1) {
      return snprintf(source, size,
                      "#version 450\n"
                      "layout(binding = 0) uniform sampler2D tex0;\n"
                      "layout(location = 0) in vec4 color0;\n"
                      "layout(location = 1) in vec3 coord0;\n"
                      "layout(location = 0) out vec4 fragColor;\n"
                      "void main() { fragColor = color0 * texture(tex0, coord0.xy); }\n") <
             (int) size;
   }
   return gx_tev_pixel_glsl(id, source, size, NULL);
}
