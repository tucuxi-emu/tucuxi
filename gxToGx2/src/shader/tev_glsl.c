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

/* Where a value comes from, for what is known of it before the shader runs. */
enum { FROM_PREV, FROM_C0, FROM_C1, FROM_C2, FROM_BYTE, FROM_KONST, FROM_ZERO };

typedef struct tev_input
{
   const char *text;
   uint8_t from;
} tev_input;

static const tev_input s_color_inputs[16] = {
   { "prev.rgb", FROM_PREV }, { "prev.aaa", FROM_PREV },
   { "c0.rgb", FROM_C0 }, { "c0.aaa", FROM_C0 },
   { "c1.rgb", FROM_C1 }, { "c1.aaa", FROM_C1 },
   { "c2.rgb", FROM_C2 }, { "c2.aaa", FROM_C2 },
   { "textemp.rgb", FROM_BYTE }, { "textemp.aaa", FROM_BYTE },
   { "rastemp.rgb", FROM_BYTE }, { "rastemp.aaa", FROM_BYTE },
   { "vec3(255.0)", FROM_BYTE }, { "vec3(128.0)", FROM_BYTE },
   { "konsttemp.rgb", FROM_KONST }, { "vec3(0.0)", FROM_ZERO },
};

static const tev_input s_alpha_inputs[8] = {
   { "prev.a", FROM_PREV }, { "c0.a", FROM_C0 }, { "c1.a", FROM_C1 }, { "c2.a", FROM_C2 },
   { "textemp.a", FROM_BYTE }, { "rastemp.a", FROM_BYTE }, { "konsttemp.a", FROM_KONST },
   { "0.0", FROM_ZERO },
};

/* The registers whose value a clamping stage left within 0..255, one bit for
 * each FROM_ register: reading them needs no masking. */
typedef struct tev_ranges
{
   uint8_t color;
   uint8_t alpha;
} tev_ranges;

static const char *const s_color_outputs[4] = { "prev.rgb", "c0.rgb", "c1.rgb", "c2.rgb" };
static const char *const s_alpha_outputs[4] = { "prev.a", "c0.a", "c1.a", "c2.a" };

/* Konst fractions 1, 7/8 ... 1/8 (selections 0-7). */
static const unsigned s_konst_fractions[8] = { 255, 223, 191, 159, 128, 96, 64, 32 };

static void
put_konst_color(text *t, unsigned sel)
{
   static const char *const swizzles[5] = { "rgb", "rrr", "ggg", "bbb", "aaa" };
   if (sel < 8) {
      put(t, "vec3(%u.0)", s_konst_fractions[sel]);
   } else if (sel >= 0x0C && sel <= 0x1F) {
      const unsigned group = sel < 0x10 ? 0u : 1u + (sel - 0x10) / 4u;
      put(t, "tev_konst[%u].%s", sel & 3u, swizzles[group]);
   } else {
      put(t, "vec3(0.0)");
   }
}

static void
put_konst_alpha(text *t, unsigned sel)
{
   static const char components[4] = { 'r', 'g', 'b', 'a' };
   if (sel < 8) {
      put(t, "%u.0", s_konst_fractions[sel]);
   } else if (sel >= 0x10 && sel <= 0x1F) {
      put(t, "tev_konst[%u].%c", sel & 3u, components[(sel - 0x10) / 4u]);
   } else {
      put(t, "0.0");
   }
}

static void
put_swizzle(text *t, const uint8_t swap[4])
{
   static const char components[4] = { 'r', 'g', 'b', 'a' };
   put(t, "%c%c%c%c", components[swap[0] & 3u], components[swap[1] & 3u],
       components[swap[2] & 3u], components[swap[3] & 3u]);
}

/* Set input a, b or c, which are 8 bits wide: "tevin_a.rgb = low8(c0.rgb)". A
 * colour input may be a register's alpha, so both of its ranges count. */
static void
put_byte_input(text *t, char name, bool alpha, const tev_input *in, unsigned konst,
               const tev_ranges *ranges)
{
   bool byte = in->from == FROM_BYTE || in->from == FROM_ZERO;
   if (in->from == FROM_KONST) {
      byte = konst < 8u; /* a fraction, not a register */
   } else if (in->from <= FROM_C2) {
      byte = (ranges->alpha >> in->from & 1u) != 0 &&
             (alpha || (ranges->color >> in->from & 1u) != 0);
   }
   put(t, byte ? "   tevin_%c.%s = %s;\n" : "   tevin_%c.%s = low8(%s);\n", name,
       alpha ? "a" : "rgb", in->text);
}

/* The integer expression of Dolphin's WriteTevRegular,
 *
 *    ((d + bias) << s) +/- ((((a << 8) + (b - a) * (c + (c >> 7))) << s) + round) >> 8
 *
 * in floats. Every value is a whole number below 2^24 or a multiple of 1/256
 * below 2^16, which a float holds exactly, so the results are the same. The
 * parts that are zero for this stage's inputs are left out. */
static void
put_regular(text *t, const char *components, const uint8_t *c, const tev_input *a,
            const tev_input *b, const tev_input *cc)
{
   static const char *const bias[4] = { "", " + 128.0", " - 128.0", "" };
   static const char *const scales[4] = { "", " * 2.0", " * 4.0", "" };
   static const char *const rounds[2] = { " + 128.0", " + 127.0" };
   const unsigned scale = c[C_SCALE] & 3u;
   const unsigned op = c[C_SUB] ? 1u : 0u;
   const char *n = components;
   if (scale == 3u) {
      put(t, "floor((");
   }
   put(t, "(tevin_d.%s%s)%s", n, bias[c[C_BIAS] & 3u], scales[scale]);
   if (a->from == FROM_ZERO && (b->from == FROM_ZERO || cc->from == FROM_ZERO)) {
      /* Nothing to mix in: the rounding alone is below 1. */
   } else if (cc->from == FROM_ZERO) {
      put(t, " %c tevin_a.%s%s", op ? '-' : '+', n, scales[scale]);
   } else {
      put(t, " %c floor((", op ? '-' : '+');
      if (a->from == FROM_ZERO) {
         put(t, "tevin_b.%s * widen(tevin_c.%s)", n, n);
      } else {
         put(t, "(tevin_a.%s * 256.0 + (tevin_b.%s - tevin_a.%s) * widen(tevin_c.%s))", n, n, n,
             n);
      }
      put(t, "%s%s) * 0.00390625)", scales[scale], scale == 3u ? "" : rounds[op]);
   }
   if (scale == 3u) {
      put(t, ") * 0.5)");
   }
}

/* d + (a OP b ? c : 0) for compare stages; the mode is scale, the op EQ. The
 * largest number compared, 24 bits, is still exact in a float. */
static void
put_compare_color(text *t, const uint8_t *c)
{
   static const char *const gt[4] = {
      "((tevin_a.r > tevin_b.r) ? tevin_c.rgb : vec3(0.0))",
      "((dot(tevin_a.rg, comp24.rg) > dot(tevin_b.rg, comp24.rg)) ? tevin_c.rgb : vec3(0.0))",
      "((dot(tevin_a.rgb, comp24) > dot(tevin_b.rgb, comp24)) ? tevin_c.rgb : vec3(0.0))",
      "(max(sign(tevin_a.rgb - tevin_b.rgb), vec3(0.0)) * tevin_c.rgb)",
   };
   static const char *const eq[4] = {
      "((tevin_a.r == tevin_b.r) ? tevin_c.rgb : vec3(0.0))",
      "((dot(tevin_a.rg, comp24.rg) == dot(tevin_b.rg, comp24.rg)) ? tevin_c.rgb : vec3(0.0))",
      "((dot(tevin_a.rgb, comp24) == dot(tevin_b.rgb, comp24)) ? tevin_c.rgb : vec3(0.0))",
      "((vec3(1.0) - sign(abs(tevin_a.rgb - tevin_b.rgb))) * tevin_c.rgb)",
   };
   put(t, "tevin_d.rgb + %s", (c[C_SUB] ? eq : gt)[c[C_SCALE] & 3u]);
}

static void
put_compare_alpha(text *t, const uint8_t *c)
{
   static const char *const gt[4] = {
      "((tevin_a.r > tevin_b.r) ? tevin_c.a : 0.0)",
      "((dot(tevin_a.rg, comp24.rg) > dot(tevin_b.rg, comp24.rg)) ? tevin_c.a : 0.0)",
      "((dot(tevin_a.rgb, comp24) > dot(tevin_b.rgb, comp24)) ? tevin_c.a : 0.0)",
      "((tevin_a.a > tevin_b.a) ? tevin_c.a : 0.0)",
   };
   static const char *const eq[4] = {
      "((tevin_a.r == tevin_b.r) ? tevin_c.a : 0.0)",
      "((dot(tevin_a.rg, comp24.rg) == dot(tevin_b.rg, comp24.rg)) ? tevin_c.a : 0.0)",
      "((dot(tevin_a.rgb, comp24) == dot(tevin_b.rgb, comp24)) ? tevin_c.a : 0.0)",
      "((tevin_a.a == tevin_b.a) ? tevin_c.a : 0.0)",
   };
   put(t, "tevin_d.a + %s", (c[C_SUB] ? eq : gt)[c[C_SCALE] & 3u]);
}

static void
put_stage(text *t, unsigned n, const uint8_t *s, unsigned texcoords, bool depth,
          tev_ranges *ranges)
{
   const uint8_t *cc = s + ST_COLOR;
   const uint8_t *ac = s + ST_ALPHA;
   put(t, "   // stage %u\n", n);

   /* Raster colour: channel 0 and 1 are the colour varyings; the alpha bump
    * channels (5, 6) and zero (7) read zero. */
   const unsigned channel = s[ST_CHANNEL];
   if (channel <= 1u) {
      put(t, "   rastemp = round(color%u * 255.0).", channel);
      put_swizzle(t, s + ST_RAS_SWAP);
      put(t, ";\n");
   } else {
      put(t, "   rastemp = vec4(0.0);\n");
   }

   if (s[ST_TEX_ENABLED] && s[ST_SLOT] != 0xFFu && texcoords > 0) {
      /* GX uses coordinate 0 when a stage names a texgen that is not
       * enabled. Dolphin guards the division by q: a zero q samples the
       * coordinate as it is. */
      const unsigned coord = s[ST_TEXCOORD] < texcoords ? s[ST_TEXCOORD] : 0u;
      put(t, "   textemp = round(255.0 * texture(tex%u, "
             "coord%u.z == 0.0 ? coord%u.xy : coord%u.xy / coord%u.z))",
          s[ST_SLOT], coord, coord, coord, coord);
      if (depth) {
         /* The depth texture is read before the swap. */
         put(t, ";\n   ztexture = ivec4(textemp);\n   textemp = textemp");
      }
      put(t, ".");
      put_swizzle(t, s + ST_TEX_SWAP);
      put(t, ";\n");
   } else if (texcoords == 0) {
      put(t, "   textemp = vec4(0.0);\n");
   } else {
      put(t, "   textemp = vec4(255.0);\n");
   }

   put(t, "   konsttemp = vec4(");
   put_konst_color(t, s[ST_KONST_COLOR]);
   put(t, ", ");
   put_konst_alpha(t, s[ST_KONST_ALPHA]);
   put(t, ");\n");

   const tev_input *color[4];
   const tev_input *alpha[4];
   for (unsigned i = 0; i < 4; i++) {
      color[i] = &s_color_inputs[cc[C_A + i] & 15u];
      alpha[i] = &s_alpha_inputs[ac[C_A + i] & 7u];
   }
   for (unsigned i = C_A; i <= C_C; i++) {
      put_byte_input(t, (char) ('a' + i), false, color[i], s[ST_KONST_COLOR], ranges);
      put_byte_input(t, (char) ('a' + i), true, alpha[i], s[ST_KONST_ALPHA], ranges);
   }
   put(t, "   tevin_d = vec4(%s, %s);\n", color[C_D]->text, alpha[C_D]->text);

   put(t, "   %s = clamp(", s_color_outputs[cc[C_DEST] & 3u]);
   if ((cc[C_BIAS] & 3u) == 3u) {
      put_compare_color(t, cc);
   } else {
      put_regular(t, "rgb", cc, color[C_A], color[C_B], color[C_C]);
   }
   put(t, cc[C_CLAMP] ? ", 0.0, 255.0);\n" : ", -1024.0, 1023.0);\n");

   put(t, "   %s = clamp(", s_alpha_outputs[ac[C_DEST] & 3u]);
   if ((ac[C_BIAS] & 3u) == 3u) {
      put_compare_alpha(t, ac);
   } else {
      put_regular(t, "a", ac, alpha[C_A], alpha[C_B], alpha[C_C]);
   }
   put(t, ac[C_CLAMP] ? ", 0.0, 255.0);\n" : ", -1024.0, 1023.0);\n");

   const uint8_t color_bit = (uint8_t) (1u << (cc[C_DEST] & 3u));
   const uint8_t alpha_bit = (uint8_t) (1u << (ac[C_DEST] & 3u));
   ranges->color = (uint8_t) (cc[C_CLAMP] ? ranges->color | color_bit : ranges->color & ~color_bit);
   ranges->alpha = (uint8_t) (ac[C_CLAMP] ? ranges->alpha | alpha_bit : ranges->alpha & ~alpha_bit);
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

/* The pixel's depth in 24 bits, changed by the depth texture. */
static void
put_depth(text *t, const uint8_t *key, bool z_texture)
{
   put(t, "   int depth = clamp(int((clip.z / clip.w * 0.5 + 0.5) * 16777216.0), 0, 16777215);\n");
   if (z_texture) {
      put(t, "   depth = (%sztexture.r * tev_ztexture.x + ztexture.g * tev_ztexture.y +\n"
             "            ztexture.b * tev_ztexture.z + ztexture.a * tev_ztexture.w +\n"
             "            tev_depth.x) & 0xFFFFFF;\n",
          key[KEY_EFFECTS] & GX_SHADER_Z_TEXTURE_ADD ? "depth + " : "");
      if (key[KEY_LOGIC] & GX_SHADER_WRITES_DEPTH) {
         put(t, "   gl_FragDepth = (float(depth) + 0.5) / 16777216.0;\n");
      }
   }
}

/* Mix in the fog's colour, as Dolphin's WriteFog. The range adjustment
 * follows libogc, which writes the factors: one for every 32 pixels from the
 * centre, times 256. Dolphin has another reading and calls it a guess. */
static void
put_fog(text *t, uint8_t effects)
{
   if (effects & GX_SHADER_FOG_ORTHO) {
      put(t, "   float fog = tev_fog.x * float(depth) / 16777216.0;\n");
   } else {
      put(t, "   float fog = tev_fog.x * 16777216.0 /\n"
             "               float(tev_depth.y - (depth >> tev_fog_color.a));\n");
   }
   if (effects & GX_SHADER_FOG_RANGE) {
      put(t, "   vec4 column = vec4(abs((clip.x / clip.w * 0.5 + 0.5) * 640.0 - tev_fog.z) / 32.0);\n"
             "   vec4 first = clamp(column - vec4(0.0, 1.0, 2.0, 3.0), 0.0, 1.0);\n"
             "   vec4 second = clamp(column - vec4(4.0, 5.0, 6.0, 7.0), 0.0, 1.0);\n"
             "   vec4 third = clamp(column - vec4(8.0, 9.0, 10.0, 11.0), 0.0, 1.0);\n"
             "   fog = fog * (1.0 + dot(first, tev_fog_range[0]) + dot(second, tev_fog_range[1]) +\n"
             "                dot(third, tev_fog_range[2]));\n");
   }
   put(t, "   fog = clamp(fog - tev_fog.y, 0.0, 1.0);\n");
   switch (effects & GX_SHADER_FOG_TYPE) {
   case 4:
      put(t, "   fog = 1.0 - exp2(-8.0 * fog);\n");
      break;
   case 5:
      put(t, "   fog = 1.0 - exp2(-8.0 * fog * fog);\n");
      break;
   case 6:
      put(t, "   fog = exp2(-8.0 * (1.0 - fog));\n");
      break;
   case 7:
      put(t, "   fog = exp2(-8.0 * (1.0 - fog) * (1.0 - fog));\n");
      break;
   default:
      break;
   }
   put(t, "   float mixed = round(fog * 256.0);\n"
          "   prev.rgb = floor((prev.rgb * (256.0 - mixed) +\n"
          "                     vec3(tev_fog_color.rgb) * mixed) * 0.00390625);\n");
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
   const uint8_t effects = id->key[KEY_EFFECTS];
   const bool fog = (effects & GX_SHADER_FOG_TYPE) != 0;
   bool z_texture = (effects & (GX_SHADER_Z_TEXTURE_ADD | GX_SHADER_Z_TEXTURE_REPLACE)) != 0;

   unsigned depth_stage = GX_TEV_STAGES;
   unsigned samplers = 0;
   for (unsigned i = 0; i < stages; i++) {
      const uint8_t *s = id->key + KEY_STAGE0 + i * STAGE_SIZE;
      if (s[ST_TEX_ENABLED] && s[ST_SLOT] != 0xFFu && s[ST_SLOT] + 1u > samplers) {
         samplers = s[ST_SLOT] + 1u;
      }
      if (s[ST_TEX_ENABLED] && s[ST_SLOT] != 0xFFu && texcoords > 0) {
         depth_stage = i;
      }
   }

   z_texture = z_texture && depth_stage < GX_TEV_STAGES;

   put(&t, "#version 450\n"
           "// TEV, %u stage%s (gxToGx2 tev_glsl %u)\n"
           "layout(std140, binding = %u) uniform TevState\n"
           "{\n"
           "   vec4 tev_registers[4];\n"
           "   vec4 tev_konst[4];\n"
           "   vec4 tev_alpha_ref;\n",
       stages, stages == 1u ? "" : "s", GX_TEV_GLSL_VERSION, GX_TEV_UNIFORM_BINDING);
   if (fog || z_texture) {
      put(&t, "   ivec4 tev_fog_color;\n"
              "   ivec4 tev_ztexture;\n"
              "   ivec4 tev_depth;\n"
              "   vec4 tev_fog;\n"
              "   vec4 tev_fog_range[3];\n");
   }
   put(&t, "};\n");
   for (unsigned s = 0; s < samplers && texcoords > 0; s++) {
      put(&t, "layout(binding = %u) uniform sampler2D tex%u;\n", s, s);
   }
   put(&t, "layout(location = %u) in vec4 color0;\n", GX_TEV_LOCATION_COLOR0);
   put(&t, "layout(location = %u) in vec4 color1;\n", GX_TEV_LOCATION_COLOR1);
   for (unsigned c = 0; c < texcoords; c++) {
      put(&t, "layout(location = %u) in vec3 coord%u;\n", GX_TEV_LOCATION_COORD0 + c, c);
   }
   if (fog || z_texture) {
      put(&t, "layout(location = %u) in vec4 clip;\n", GX_TEV_LOCATION_CLIP);
   }
   put(&t, "layout(location = 0) out vec4 frag_color;\n"
           "\n"
           "// The low 8 bits of a whole number, and c + (c >> 7).\n"
           "vec3 low8(vec3 v) { return v - floor(v * 0.00390625) * 256.0; }\n"
           "float low8(float v) { return v - floor(v * 0.00390625) * 256.0; }\n"
           "vec3 widen(vec3 c) { return c + step(128.0, c); }\n"
           "float widen(float c) { return c + step(128.0, c); }\n"
           "\n"
           "void main()\n"
           "{\n"
           "   vec4 prev = tev_registers[0];\n"
           "   vec4 c0 = tev_registers[1];\n"
           "   vec4 c1 = tev_registers[2];\n"
           "   vec4 c2 = tev_registers[3];\n"
           "   const vec3 comp24 = vec3(1.0, 256.0, 65536.0);\n"
           "   vec4 rastemp, textemp, konsttemp, tevin_a, tevin_b, tevin_c, tevin_d;\n");
   if (z_texture) {
      put(&t, "   ivec4 ztexture;\n");
   }

   tev_ranges ranges = { 0, 0 };
   for (unsigned i = 0; i < stages; i++) {
      put_stage(&t, i, id->key + KEY_STAGE0 + i * STAGE_SIZE, texcoords,
                z_texture && i == depth_stage, &ranges);
   }

   /* The last stage's result is output, whatever its destination. */
   const uint8_t *last = id->key + KEY_STAGE0 + (stages - 1u) * STAGE_SIZE;
   if ((last[ST_COLOR + C_DEST] & 3u) != 0u) {
      put(&t, "   prev.rgb = %s;\n", s_color_outputs[last[ST_COLOR + C_DEST] & 3u]);
   }
   if ((last[ST_ALPHA + C_DEST] & 3u) != 0u) {
      put(&t, "   prev.a = %s;\n", s_alpha_outputs[last[ST_ALPHA + C_DEST] & 3u]);
   }
   if (!last[ST_COLOR + C_CLAMP]) {
      put(&t, "   prev.rgb = low8(prev.rgb);\n");
   }
   if (!last[ST_ALPHA + C_CLAMP]) {
      put(&t, "   prev.a = low8(prev.a);\n");
   }
   put_alpha_test(&t, id->key);
   put(&t, "   // An alpha of 1 passes the alpha test but blends as 0.\n"
           "   if (prev.a == 1.0) {\n"
           "      prev.a = 0.0;\n"
           "   }\n");
   if (fog || z_texture) {
      put_depth(&t, id->key, z_texture);
   }
   if (fog) {
      put_fog(&t, effects);
   }
   if (effects & GX_SHADER_FIXED_ALPHA) {
      put(&t, "   prev.a = tev_alpha_ref.z;\n");
   }
   put(&t, "   frag_color = prev / 255.0;\n"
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
   put(&t, "layout(location = %u) out vec4 clip;\n", GX_TEV_LOCATION_CLIP);
   put(&t, "layout(location = %u) out vec4 color0;\n", GX_TEV_LOCATION_COLOR0);
   put(&t, "layout(location = %u) out vec4 color1;\n", GX_TEV_LOCATION_COLOR1);
   for (unsigned c = 0; c < texcoords; c++) {
      put(&t, "layout(location = %u) out vec3 coord%u;\n", GX_TEV_LOCATION_COORD0 + c, c);
   }
   put(&t, "void main()\n"
           "{\n"
           "   gl_Position = in_position;\n"
           "   clip = in_position;\n"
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

/* A register's 20 bits are the top of a float. */
static float
fog_float(uint32_t value)
{
   const uint32_t bits = (value & 0xFFFFFu) << 12;
   float out;
   memcpy(&out, &bits, sizeof(out));
   return out;
}

static bool
is_infinite(uint32_t value)
{
   return ((value >> 11) & 0xFFu) == 0xFFu;
}

static void
fog_uniforms(const gx_fog *fog, gx_tev_uniforms *out)
{
   out->fog[0] = fog_float(fog->a);
   out->fog[1] = fog_float(fog->c);
   if (is_infinite(fog->a) && is_infinite(fog->c)) {
      /* All fog, or none, by the signs (Dolphin's FogParams::GetC()). */
      const bool all = ((fog->a | fog->c) & (1u << 19)) == 0;
      out->fog[0] = 0.0f;
      out->fog[1] = all ? -2.0f : 2.0f;
   }
   out->depth[1] = (int32_t) (fog->b_magnitude & 0xFFFFFFu);
   out->fog_color[0] = (int32_t) ((fog->color >> 16) & 0xFFu);
   out->fog_color[1] = (int32_t) ((fog->color >> 8) & 0xFFu);
   out->fog_color[2] = (int32_t) (fog->color & 0xFFu);
   out->fog_color[3] = (int32_t) fog->b_shift;
   if (fog->range[0]) {
      out->fog[2] = (float) (int32_t) (fog->range[0] & 0x3FFu) - 342.0f;
      float before = 1.0f;
      for (unsigned i = 0; i < 10u; i++) {
         const uint32_t pair = fog->range[1u + i / 2u];
         const float factor = (float) ((i & 1u ? pair >> 12 : pair) & 0xFFFu) / 256.0f;
         out->fog_range[i / 4u][i % 4u] = factor - before;
         before = factor;
      }
   }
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
         out->registers[r][c] = (float) state->tev_registers[r][c];
         out->konst[r][c] = (float) state->tev_konst[r][c];
      }
   }
   out->alpha_ref[0] = (float) state->alpha.ref0;
   out->alpha_ref[1] = (float) state->alpha.ref1;
   out->alpha_ref[2] = (float) state->dst_alpha.value;
   if (gx_fog_type(&state->fog) != 0) {
      fog_uniforms(&state->fog, out);
   }
   if (state->z_texture.op != 0) {
      static const int32_t weights[4][4] = {
         { 0, 0, 0, 1 }, { 1, 0, 0, 256 }, { 65536, 256, 1, 0 }, { 0, 0, 0, 0 },
      };
      memcpy(out->z_texture, weights[state->z_texture.type & 3u], sizeof(out->z_texture));
      out->depth[0] = (int32_t) state->z_texture.bias;
   }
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
