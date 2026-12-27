/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief TEV pixel shaders in GLSL, from shader IDs.
 *
 * The combiner expressions, input and konst tables, compare modes and the
 * output and alpha test rules follow Dolphin's
 * Source/Core/VideoCommon/PixelShaderGen.cpp (GPL-2.0-or-later), which is
 * checked against hardware.
 */

#include "gx/tev_glsl.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* Key layout (gx/shader_id.h): an 8-byte header, then 32 bytes per stage. */
enum {
   KEY_VERSION = 0,
   KEY_STAGES = 1,
   KEY_TEXCOORDS = 2,
   KEY_COMP0 = 4,
   KEY_COMP1 = 5,
   KEY_LOGIC = 6,
   KEY_EFFECTS = 7,
   KEY_STAGE0 = 8,
   STAGE_SIZE = 32,
   ST_COLOR = 0,  /* a, b, c, d, bias, subtract, clamp, scale, dest */
   ST_ALPHA = 9,
   ST_SLOT = 18,
   ST_TEXCOORD = 19,
   ST_TEX_ENABLED = 20,
   ST_CHANNEL = 21,
   ST_KONST_COLOR = 22,
   ST_KONST_ALPHA = 23,
   ST_RAS_SWAP = 24,
   ST_TEX_SWAP = 28
};
enum { C_A, C_B, C_C, C_D, C_BIAS, C_SUB, C_CLAMP, C_SCALE, C_DEST };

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

static const char *const s_color_inputs[16] = {
   "prev.rgb", "prev.aaa", "c0.rgb", "c0.aaa", "c1.rgb", "c1.aaa", "c2.rgb", "c2.aaa",
   "textemp.rgb", "textemp.aaa", "rastemp.rgb", "rastemp.aaa",
   "ivec3(255, 255, 255)", "ivec3(128, 128, 128)", "konsttemp.rgb", "ivec3(0, 0, 0)",
};

static const char *const s_alpha_inputs[8] = {
   "prev.a", "c0.a", "c1.a", "c2.a", "textemp.a", "rastemp.a", "konsttemp.a", "0",
};

static const char *const s_color_outputs[4] = { "prev.rgb", "c0.rgb", "c1.rgb", "c2.rgb" };
static const char *const s_alpha_outputs[4] = { "prev.a", "c0.a", "c1.a", "c2.a" };

/* Konst fractions 1, 7/8 ... 1/8 (selections 0-7). */
static const unsigned s_konst_fractions[8] = { 255, 223, 191, 159, 128, 96, 64, 32 };

static void
put_konst_color(text *t, unsigned sel)
{
   static const char *const swizzles[5] = { "rgb", "rrr", "ggg", "bbb", "aaa" };
   if (sel < 8) {
      const unsigned v = s_konst_fractions[sel];
      put(t, "ivec3(%u, %u, %u)", v, v, v);
   } else if (sel >= 0x0C && sel <= 0x1F) {
      const unsigned group = sel < 0x10 ? 0u : 1u + (sel - 0x10) / 4u;
      put(t, "tev_konst[%u].%s", sel & 3u, swizzles[group]);
   } else {
      put(t, "ivec3(0, 0, 0)");
   }
}

static void
put_konst_alpha(text *t, unsigned sel)
{
   static const char components[4] = { 'r', 'g', 'b', 'a' };
   if (sel < 8) {
      put(t, "%u", s_konst_fractions[sel]);
   } else if (sel >= 0x10 && sel <= 0x1F) {
      put(t, "tev_konst[%u].%c", sel & 3u, components[(sel - 0x10) / 4u]);
   } else {
      put(t, "0");
   }
}

static void
put_swizzle(text *t, const uint8_t swap[4])
{
   static const char components[4] = { 'r', 'g', 'b', 'a' };
   put(t, "%c%c%c%c", components[swap[0] & 3u], components[swap[1] & 3u],
       components[swap[2] & 3u], components[swap[3] & 3u]);
}

/* (d + bias) << s +/- lerp, as Dolphin's WriteTevRegular. */
static void
put_regular(text *t, const char *components, const uint8_t *c)
{
   static const char *const bias[4] = { "", " + 128", " - 128", "" };
   static const char *const scale_left[4] = { "", " << 1", " << 2", "" };
   static const char *const scale_right[4] = { "", "", "", " >> 1" };
   static const char *const lerp_bias[2] = { " + 128", " + 127" };
   const unsigned scale = c[C_SCALE] & 3u;
   const unsigned op = c[C_SUB] ? 1u : 0u;
   put(t, "(((tevin_d.%s%s)%s)", components, bias[c[C_BIAS] & 3u], scale_left[scale]);
   put(t, " %c ", op ? '-' : '+');
   put(t, "(((((tevin_a.%s << 8) + (tevin_b.%s - tevin_a.%s) * (tevin_c.%s + (tevin_c.%s >> 7)))"
          "%s)%s) >> 8)",
       components, components, components, components, components, scale_left[scale],
       scale == 3u ? "" : lerp_bias[op]);
   put(t, ")%s", scale_right[scale]);
}

/* d + (a OP b ? c : 0) for compare stages; the mode is scale, the op EQ. */
static void
put_compare_color(text *t, const uint8_t *c)
{
   static const char *const gt[4] = {
      "((tevin_a.r > tevin_b.r) ? tevin_c.rgb : ivec3(0, 0, 0))",
      "((idot(tevin_a.rgb, comp16) > idot(tevin_b.rgb, comp16)) ? tevin_c.rgb : ivec3(0, 0, 0))",
      "((idot(tevin_a.rgb, comp24) > idot(tevin_b.rgb, comp24)) ? tevin_c.rgb : ivec3(0, 0, 0))",
      "(max(sign(tevin_a.rgb - tevin_b.rgb), ivec3(0, 0, 0)) * tevin_c.rgb)",
   };
   static const char *const eq[4] = {
      "((tevin_a.r == tevin_b.r) ? tevin_c.rgb : ivec3(0, 0, 0))",
      "((idot(tevin_a.rgb, comp16) == idot(tevin_b.rgb, comp16)) ? tevin_c.rgb : ivec3(0, 0, 0))",
      "((idot(tevin_a.rgb, comp24) == idot(tevin_b.rgb, comp24)) ? tevin_c.rgb : ivec3(0, 0, 0))",
      "((ivec3(1, 1, 1) - sign(abs(tevin_a.rgb - tevin_b.rgb))) * tevin_c.rgb)",
   };
   put(t, "tevin_d.rgb + %s", (c[C_SUB] ? eq : gt)[c[C_SCALE] & 3u]);
}

static void
put_compare_alpha(text *t, const uint8_t *c)
{
   static const char *const gt[4] = {
      "((tevin_a.r > tevin_b.r) ? tevin_c.a : 0)",
      "((idot(tevin_a.rgb, comp16) > idot(tevin_b.rgb, comp16)) ? tevin_c.a : 0)",
      "((idot(tevin_a.rgb, comp24) > idot(tevin_b.rgb, comp24)) ? tevin_c.a : 0)",
      "((tevin_a.a > tevin_b.a) ? tevin_c.a : 0)",
   };
   static const char *const eq[4] = {
      "((tevin_a.r == tevin_b.r) ? tevin_c.a : 0)",
      "((idot(tevin_a.rgb, comp16) == idot(tevin_b.rgb, comp16)) ? tevin_c.a : 0)",
      "((idot(tevin_a.rgb, comp24) == idot(tevin_b.rgb, comp24)) ? tevin_c.a : 0)",
      "((tevin_a.a == tevin_b.a) ? tevin_c.a : 0)",
   };
   put(t, "tevin_d.a + %s", (c[C_SUB] ? eq : gt)[c[C_SCALE] & 3u]);
}

static void
put_stage(text *t, unsigned n, const uint8_t *s, unsigned texcoords)
{
   const uint8_t *cc = s + ST_COLOR;
   const uint8_t *ac = s + ST_ALPHA;
   put(t, "   // stage %u\n", n);

   /* Raster colour: channel 0 and 1 are the colour varyings; the alpha bump
    * channels (5, 6) and zero (7) read zero. */
   const unsigned channel = s[ST_CHANNEL];
   if (channel <= 1u) {
      put(t, "   rastemp = ivec4(round(color%u * 255.0)).", channel);
      put_swizzle(t, s + ST_RAS_SWAP);
      put(t, ";\n");
   } else {
      put(t, "   rastemp = ivec4(0, 0, 0, 0);\n");
   }

   if (s[ST_TEX_ENABLED] && s[ST_SLOT] != 0xFFu && texcoords > 0) {
      /* GX uses coordinate 0 when a stage names a texgen that is not
       * enabled. Dolphin guards the division by q: a zero q samples the
       * coordinate as it is. */
      const unsigned coord = s[ST_TEXCOORD] < texcoords ? s[ST_TEXCOORD] : 0u;
      put(t, "   textemp = ivec4(round(255.0 * texture(tex%u, "
             "coord%u.z == 0.0 ? coord%u.xy : coord%u.xy / coord%u.z))).",
          s[ST_SLOT], coord, coord, coord, coord);
      put_swizzle(t, s + ST_TEX_SWAP);
      put(t, ";\n");
   } else if (texcoords == 0) {
      put(t, "   textemp = ivec4(0, 0, 0, 0);\n");
   } else {
      put(t, "   textemp = ivec4(255, 255, 255, 255);\n");
   }

   put(t, "   konsttemp = ivec4(");
   put_konst_color(t, s[ST_KONST_COLOR]);
   put(t, ", ");
   put_konst_alpha(t, s[ST_KONST_ALPHA]);
   put(t, ");\n");

   put(t, "   tevin_a = ivec4(%s, %s) & ivec4(255, 255, 255, 255);\n",
       s_color_inputs[cc[C_A] & 15u], s_alpha_inputs[ac[C_A] & 7u]);
   put(t, "   tevin_b = ivec4(%s, %s) & ivec4(255, 255, 255, 255);\n",
       s_color_inputs[cc[C_B] & 15u], s_alpha_inputs[ac[C_B] & 7u]);
   put(t, "   tevin_c = ivec4(%s, %s) & ivec4(255, 255, 255, 255);\n",
       s_color_inputs[cc[C_C] & 15u], s_alpha_inputs[ac[C_C] & 7u]);
   put(t, "   tevin_d = ivec4(%s, %s);\n", s_color_inputs[cc[C_D] & 15u],
       s_alpha_inputs[ac[C_D] & 7u]);

   put(t, "   %s = clamp(", s_color_outputs[cc[C_DEST] & 3u]);
   if ((cc[C_BIAS] & 3u) == 3u) {
      put_compare_color(t, cc);
   } else {
      put_regular(t, "rgb", cc);
   }
   put(t, cc[C_CLAMP] ? ", ivec3(0, 0, 0), ivec3(255, 255, 255));\n"
                      : ", ivec3(-1024, -1024, -1024), ivec3(1023, 1023, 1023));\n");

   put(t, "   %s = clamp(", s_alpha_outputs[ac[C_DEST] & 3u]);
   if ((ac[C_BIAS] & 3u) == 3u) {
      put_compare_alpha(t, ac);
   } else {
      put_regular(t, "a", ac);
   }
   put(t, ac[C_CLAMP] ? ", 0, 255);\n" : ", -1024, 1023);\n");
}

static void
put_alpha_test(text *t, const uint8_t *key)
{
   static const char *const funcs[8] = {
      "(false)", "(prev.a < %s)", "(prev.a == %s)", "(prev.a <= %s)",
      "(prev.a > %s)", "(prev.a != %s)", "(prev.a >= %s)", "(true)",
   };
   static const char *const logic[4] = { " && ", " || ", " != ", " == " };
   const unsigned comp0 = key[KEY_COMP0] & 7u;
   const unsigned comp1 = key[KEY_COMP1] & 7u;
   const unsigned op = key[KEY_LOGIC] & 3u;
   /* Always-pass tests need no code: ALWAYS and ALWAYS, ALWAYS or anything. */
   if ((comp0 == 7u && comp1 == 7u && op != 2u) ||
       (op == 1u && (comp0 == 7u || comp1 == 7u))) {
      return;
   }
   put(t, "   if (!(");
   put(t, funcs[comp0], "tev_alpha_ref.x");
   put(t, "%s", logic[op]);
   put(t, funcs[comp1], "tev_alpha_ref.y");
   put(t, ")) {\n      discard;\n   }\n");
}

bool
gx_tev_pixel_glsl(const gx_shader_id *id, char *out, size_t size, size_t *length)
{
   if (!id || !out || size == 0 || id->key[KEY_VERSION] != GX_SHADER_ID_VERSION) {
      return false;
   }
   const unsigned stages = id->key[KEY_STAGES];
   const unsigned texcoords = id->key[KEY_TEXCOORDS];
   if (stages < 1u || stages > GX_TEV_STAGES || texcoords > 8u) {
      return false;
   }
   text t = { out, size, 0, false };

   unsigned samplers = 0;
   for (unsigned i = 0; i < stages; i++) {
      const uint8_t *s = id->key + KEY_STAGE0 + i * STAGE_SIZE;
      if (s[ST_TEX_ENABLED] && s[ST_SLOT] != 0xFFu && s[ST_SLOT] + 1u > samplers) {
         samplers = s[ST_SLOT] + 1u;
      }
   }

   put(&t, "#version 450\n"
           "// TEV, %u stage%s (gxToGx2 tev_glsl %u)\n"
           "layout(std140, binding = %u) uniform TevState\n"
           "{\n"
           "   ivec4 tev_registers[4];\n"
           "   ivec4 tev_konst[4];\n"
           "   ivec4 tev_alpha_ref;\n"
           "};\n",
       stages, stages == 1u ? "" : "s", GX_TEV_GLSL_VERSION, GX_TEV_UNIFORM_BINDING);
   for (unsigned s = 0; s < samplers && texcoords > 0; s++) {
      put(&t, "layout(binding = %u) uniform sampler2D tex%u;\n", s, s);
   }
   put(&t, "layout(location = %u) in vec4 color0;\n", GX_TEV_LOCATION_COLOR0);
   put(&t, "layout(location = %u) in vec4 color1;\n", GX_TEV_LOCATION_COLOR1);
   for (unsigned c = 0; c < texcoords; c++) {
      put(&t, "layout(location = %u) in vec3 coord%u;\n", GX_TEV_LOCATION_COORD0 + c, c);
   }
   put(&t, "layout(location = 0) out vec4 frag_color;\n"
           "\n"
           "int idot(ivec3 a, ivec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }\n"
           "\n"
           "void main()\n"
           "{\n"
           "   ivec4 prev = tev_registers[0];\n"
           "   ivec4 c0 = tev_registers[1];\n"
           "   ivec4 c1 = tev_registers[2];\n"
           "   ivec4 c2 = tev_registers[3];\n"
           "   ivec3 comp16 = ivec3(1, 256, 0);\n"
           "   ivec3 comp24 = ivec3(1, 256, 256 * 256);\n"
           "   ivec4 rastemp, textemp, konsttemp, tevin_a, tevin_b, tevin_c, tevin_d;\n");

   for (unsigned i = 0; i < stages; i++) {
      put_stage(&t, i, id->key + KEY_STAGE0 + i * STAGE_SIZE, texcoords);
   }

   /* The last stage's result is output, whatever its destination. */
   const uint8_t *last = id->key + KEY_STAGE0 + (stages - 1u) * STAGE_SIZE;
   if ((last[ST_COLOR + C_DEST] & 3u) != 0u) {
      put(&t, "   prev.rgb = %s;\n", s_color_outputs[last[ST_COLOR + C_DEST] & 3u]);
   }
   if ((last[ST_ALPHA + C_DEST] & 3u) != 0u) {
      put(&t, "   prev.a = %s;\n", s_alpha_outputs[last[ST_ALPHA + C_DEST] & 3u]);
   }
   put(&t, "   prev = prev & ivec4(255, 255, 255, 255);\n");
   put_alpha_test(&t, id->key);
   put(&t, "   // An alpha of 1 passes the alpha test but blends as 0.\n"
           "   if (prev.a == 1) {\n"
           "      prev.a = 0;\n"
           "   }\n");
   if (id->key[KEY_EFFECTS] & GX_SHADER_FIXED_ALPHA) {
      put(&t, "   prev.a = tev_alpha_ref.z;\n");
   }
   put(&t, "   frag_color = vec4(prev) / 255.0;\n"
           "}\n");

   if (t.overflow) {
      return false;
   }
   if (length) {
      *length = t.used;
   }
   return true;
}

bool
gx_tev_vertex_glsl(unsigned texcoords, char *out, size_t size, size_t *length)
{
   if (!out || size == 0 || texcoords > 8u) {
      return false;
   }
   text t = { out, size, 0, false };
   put(&t, "#version 450\n"
           "// Pass-through for gxToGx2 frames (clip-space positions), %u coordinate%s\n"
           "layout(location = 0) in vec4 in_position;\n"
           "layout(location = 1) in vec4 in_color0;\n"
           "layout(location = 2) in vec4 in_color1;\n",
       texcoords, texcoords == 1u ? "" : "s");
   for (unsigned c = 0; c < texcoords; c++) {
      put(&t, "layout(location = %u) in vec3 in_coord%u;\n", 3u + c, c);
   }
   put(&t, "layout(location = %u) out vec4 color0;\n", GX_TEV_LOCATION_COLOR0);
   put(&t, "layout(location = %u) out vec4 color1;\n", GX_TEV_LOCATION_COLOR1);
   for (unsigned c = 0; c < texcoords; c++) {
      put(&t, "layout(location = %u) out vec3 coord%u;\n", GX_TEV_LOCATION_COORD0 + c, c);
   }
   put(&t, "void main()\n"
           "{\n"
           "   gl_Position = in_position;\n"
           "   color0 = in_color0;\n"
           "   color1 = in_color1;\n");
   for (unsigned c = 0; c < texcoords; c++) {
      put(&t, "   coord%u = in_coord%u;\n", c, c);
   }
   put(&t, "}\n");
   if (t.overflow) {
      return false;
   }
   if (length) {
      *length = t.used;
   }
   return true;
}

void
gx_tev_uniforms_from_state(const gx_draw_state *state, gx_tev_uniforms *out)
{
   memset(out, 0, sizeof(*out));
   if (!state) {
      return;
   }
   for (unsigned r = 0; r < GX_TEV_REGISTERS; r++) {
      for (unsigned c = 0; c < 4; c++) {
         out->registers[r][c] = state->tev_registers[r][c];
         out->konst[r][c] = state->tev_konst[r][c];
      }
   }
   out->alpha_ref[0] = state->alpha.ref0;
   out->alpha_ref[1] = state->alpha.ref1;
   out->alpha_ref[2] = state->dst_alpha.value;
}

void
gx_tev_uniforms_write(const gx_tev_uniforms *uniforms, uint8_t out[GX_TEV_UNIFORM_BYTES])
{
   int32_t words[GX_TEV_UNIFORM_BYTES / 4u];
   memcpy(words, uniforms, sizeof(words));
   for (unsigned i = 0; i < GX_TEV_UNIFORM_BYTES / 4u; i++) {
      const uint32_t word = (uint32_t) words[i];
      out[i * 4u] = (uint8_t) word;
      out[i * 4u + 1u] = (uint8_t) (word >> 8);
      out[i * 4u + 2u] = (uint8_t) (word >> 16);
      out[i * 4u + 3u] = (uint8_t) (word >> 24);
   }
}
