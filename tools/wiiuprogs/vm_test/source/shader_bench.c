/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "shader_bench.h"

#include <stdarg.h>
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
   unsigned queued = 0;
   for (unsigned probe = 0; probe < SHADER_BENCH_PROBES; probe++) {
      gx_shader_id id;
      probe_id(&id, probe);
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
   return queued;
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

/* Append to a bounded buffer; `*used` stops growing once it is full. */
typedef struct text
{
   char *out;
   size_t size;
   size_t used;
   bool overflow;
} text;

static void
put(text *t, const char *format, ...)
{
   if (t->overflow) {
      return;
   }
   va_list args;
   va_start(args, format);
   const int n = vsnprintf(t->out + t->used, t->size - t->used, format, args);
   va_end(args);
   if (n < 0 || (size_t) n >= t->size - t->used) {
      t->overflow = true;
      return;
   }
   t->used += (size_t) n;
}

static const char *
color_input(unsigned selector, unsigned konst)
{
   static char konst_text[24];
   switch (selector) {
   case CC_CPREV: return "prev.rgb";
   case 1: return "prev.aaa";
   case CC_C0: return "regs[1].rgb";
   case 3: return "regs[1].aaa";
   case 4: return "regs[2].rgb";
   case 5: return "regs[2].aaa";
   case 6: return "regs[3].rgb";
   case 7: return "regs[3].aaa";
   case CC_TEXC: return "tex.rgb";
   case CC_TEXA: return "tex.aaa";
   case CC_RASC: return "ras.rgb";
   case CC_RASA: return "ras.aaa";
   case CC_ONE: return "vec3(1.0)";
   case CC_HALF: return "vec3(0.5)";
   case CC_KONST:
      snprintf(konst_text, sizeof(konst_text), "konst[%u].rgb", konst & 3u);
      return konst_text;
   default: return "vec3(0.0)";
   }
}

static const char *
alpha_input(unsigned selector, unsigned konst)
{
   static char konst_text[24];
   switch (selector) {
   case CA_APREV: return "prev.a";
   case CA_A0: return "regs[1].a";
   case 2: return "regs[2].a";
   case 3: return "regs[3].a";
   case CA_TEXA: return "tex.a";
   case CA_RASA: return "ras.a";
   case CA_KONST:
      snprintf(konst_text, sizeof(konst_text), "konst[%u].a", konst & 3u);
      return konst_text;
   default: return "0.0";
   }
}

/* d +/- mix(a, b, c), biased, scaled and clamped, from 9 key bytes. */
static void
put_combine(text *t, const char *type, const uint8_t *c, const char *a, const char *b,
            const char *sel, const char *d)
{
   static const char *bias[4] = { "", " + 0.5", " - 0.5", "" };
   static const char *scale[4] = { "1.0", "2.0", "4.0", "0.5" };
   put(t, "      %s v = (%s %s mix(%s, %s, %s)%s) * %s;\n", type, d, c[5] ? "-" : "+", a, b, sel,
       bias[c[4] & 3u], scale[c[7] & 3u]);
   if (c[6]) {
      put(t, "      v = clamp(v, 0.0, 1.0);\n");
   }
}

static void
write_probe(text *t, unsigned probe)
{
   if (probe == 0) {
      put(t, "#version 330 core\n"
             "in vec4 color0;\n"
             "layout(location = 0) out vec4 fragColor;\n"
             "void main() { fragColor = color0; }\n");
   } else {
      put(t, "#version 450\n"
             "layout(binding = 0) uniform sampler2D tex0;\n"
             "layout(location = 0) in vec4 color0;\n"
             "layout(location = 1) in vec3 coord0;\n"
             "layout(location = 0) out vec4 fragColor;\n"
             "void main() { fragColor = color0 * texture(tex0, coord0.xy); }\n");
   }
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
   text t = { source, size, 0, false };
   if (probe >= 0) {
      write_probe(&t, (unsigned) probe);
      return !t.overflow;
   }

   const unsigned coords = id->key[2];
   const uint8_t *stage_keys = id->key + 8;
   unsigned samplers = 0;
   for (unsigned i = 0; i < stages; i++) {
      const uint8_t slot = stage_keys[i * 32u + 18u];
      if (slot != 0xFF && slot + 1u > samplers) {
         samplers = slot + 1u;
      }
   }

   put(&t, "#version 330 core\n"
           "layout(std140) uniform Tev\n"
           "{\n"
           "   vec4 regs[4];\n"
           "   vec4 konst[4];\n"
           "};\n");
   for (unsigned s = 0; s < samplers; s++) {
      put(&t, "uniform sampler2D tex%u;\n", s);
   }
   put(&t, "in vec4 color0;\n");
   for (unsigned c = 0; c < coords; c++) {
      put(&t, "in vec3 coord%u;\n", c);
   }
   put(&t, "layout(location = 0) out vec4 fragColor;\n"
           "void main()\n"
           "{\n"
           "   vec4 prev = regs[0];\n"
           "   vec4 ras = color0;\n");
   for (unsigned i = 0; i < stages; i++) {
      const uint8_t *k = stage_keys + i * 32u;
      const uint8_t *color = k;
      const uint8_t *alpha = k + 9;
      const uint8_t slot = k[18];
      const unsigned coord = coords ? k[19] % coords : 0;
      put(&t, "   {\n");
      if (slot != 0xFF && coords) {
         put(&t, "      vec4 tex = texture(tex%u, coord%u.xy / coord%u.z);\n", slot, coord, coord);
      } else {
         put(&t, "      vec4 tex = vec4(0.0);\n");
      }
      put(&t, "      vec4 out_value;\n      {\n");
      put_combine(&t, "vec3", color, color_input(color[0], k[22]), color_input(color[1], k[22]),
                  color_input(color[2], k[22]), color_input(color[3], k[22]));
      put(&t, "      out_value.rgb = v;\n      }\n      {\n");
      put_combine(&t, "float", alpha, alpha_input(alpha[0], k[23]),
                  alpha_input(alpha[1], k[23]), alpha_input(alpha[2], k[23]),
                  alpha_input(alpha[3], k[23]));
      put(&t, "      out_value.a = v;\n      }\n      prev = out_value;\n   }\n");
   }
   put(&t, "   fragColor = prev;\n}\n");
   return !t.overflow;
}
