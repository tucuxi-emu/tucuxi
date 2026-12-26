/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The short vertex path against the general one: the same draws go through
 * both, and the frames must agree. */
#include "test.h"

#include <math.h>
#include <string.h>

#include "gx/draw.h"
#include "gx/vertex_loop.h"

#define VERTICES 37u /* more than two batches, and not a multiple */

static gx_frame s_short;
static gx_frame s_general;
static uint32_t s_random = 1;

static float
number(void)
{
   s_random = s_random * 1103515245u + 12345u;
   return (float) ((s_random >> 16) & 0x7FFFu) / 8192.0f - 2.0f;
}

static uint32_t
bits(float value)
{
   uint32_t word;
   memcpy(&word, &value, sizeof(word));
   return word;
}

static void
put(uint8_t *bytes, uint32_t word)
{
   bytes[0] = (uint8_t) (word >> 24);
   bytes[1] = (uint8_t) (word >> 16);
   bytes[2] = (uint8_t) (word >> 8);
   bytes[3] = (uint8_t) word;
}

typedef struct setup
{
   uint32_t vcd_lo, vcd_hi, vat_a;
   unsigned channels;
   uint32_t color_control, alpha_control;
   unsigned texgens;
   uint32_t texgen_info;
   bool dual;
   bool perspective;
   bool fits; /* expected of gx_vertex_loop_prepare() */
} setup;

static void
xf(gx_frame_builder *builder, uint32_t address, uint32_t word)
{
   uint8_t bytes[4];
   put(bytes, word);
   gx_frame_builder_on_xf(builder, (uint16_t) address, bytes, 1);
}

static void
draw(const setup *s, bool general, gx_frame *frame, uint8_t *bytes, bool *fits)
{
   static gx_fifo_decoder decoder;
   static gx_frame_builder builder;
   gx_fifo_callbacks callbacks;
   memset(&callbacks, 0, sizeof(callbacks));
   gx_fifo_decoder_init(&decoder, &callbacks);
   gx_frame_builder_init(&builder, &decoder, frame);
   builder.general_only = general;
   gx_cp_load(&decoder.cp, 0x50, s->vcd_lo);
   gx_cp_load(&decoder.cp, 0x60, s->vcd_hi);
   gx_cp_load(&decoder.cp, 0x70, s->vat_a);
   gx_cp_load(&decoder.cp, 0x30, 3u);
   s_random = 7;
   for (unsigned i = 0; i < 0x100u; i++) {
      xf(&builder, i, bits(number()));
      xf(&builder, 0x500u + i, bits(number()));
   }
   xf(&builder, 0x1018, 3u | (6u << 6) | (9u << 12));
   for (unsigned i = 0; i < 6; i++) {
      xf(&builder, 0x1020u + i, bits(number()));
   }
   xf(&builder, 0x1026, s->perspective ? 0u : 1u);
   static const float viewport[6] = { 300, -200, 1, 700, 600, 1 };
   for (unsigned i = 0; i < 6; i++) {
      xf(&builder, 0x101Au + i, bits(viewport[i]));
   }
   xf(&builder, 0x1009, s->channels);
   xf(&builder, 0x100C, 0x12345678u);
   xf(&builder, 0x100E, s->color_control);
   xf(&builder, 0x1010, s->alpha_control);
   xf(&builder, 0x103F, s->texgens);
   xf(&builder, 0x1012, s->dual);
   for (unsigned t = 0; t < s->texgens; t++) {
      xf(&builder, 0x1040u + t, s->texgen_info + (t << 7)); /* TEX t */
      xf(&builder, 0x1050u + t, 5u);
   }
   const gx_primitive_command command = {
      .primitive = GX_PRIMITIVE_TRIANGLE_STRIP,
      .vat = 0,
      .count = VERTICES,
      .vertex_size = gx_cp_vertex_size(&decoder.cp, 0),
   };
   GX_CHECK(command.vertex_size > 0 && command.vertex_size % 4u == 0);
   for (uint32_t i = 0; i < VERTICES * command.vertex_size / 4u; i++) {
      put(bytes + i * 4u, bits(number()));
   }
   gx_vertex_format format = { .built = false };
   gx_vertex_format_update(&format, &decoder.cp, 0);
   gx_lighting lighting;
   gx_lighting_from_xf(&builder.xf, &lighting);
   float clip[4][4];
   gx_xf_clip_matrix(&builder.xf, 3, clip);
   gx_vertex_loop loop;
   *fits = gx_vertex_loop_prepare(&loop, &format, &builder.xf, &lighting, clip);
   gx_frame_builder_on_primitive(&builder, &command, bytes);
}

static bool
near(float a, float b)
{
   return fabsf(a - b) <= 1e-4f * (1.0f + fabsf(a));
}

static void
compare(const setup *s)
{
   /* An odd address, as after a draw command. */
   static uint8_t bytes[1 + VERTICES * 80u];
   bool fits = false;
   draw(s, false, &s_short, bytes + 1, &fits);
   GX_CHECK(fits == s->fits);
   draw(s, true, &s_general, bytes + 1, &fits);
   GX_CHECK(s_short.draw_count == 1u && s_general.draw_count == 1u);
   GX_CHECK(s_short.vertex_count == VERTICES && s_general.vertex_count == VERTICES);
   GX_CHECK(s_short.texcoord_count == VERTICES * s->texgens);
   GX_CHECK(s_general.texcoord_count == VERTICES * s->texgens);
   GX_CHECK(s_short.flags == s_general.flags);
   bool same = true;
   for (uint32_t i = 0; i < VERTICES; i++) {
      const gx_frame_vertex *a = &s_short.vertices[i];
      const gx_frame_vertex *b = &s_general.vertices[i];
      for (unsigned c = 0; c < 4; c++) {
         same = same && near(a->position[c], b->position[c]);
      }
      same = same && memcmp(a->color, b->color, 4) == 0 && memcmp(a->color1, b->color1, 4) == 0;
   }
   for (uint32_t i = 0; i < s_short.texcoord_count; i++) {
      for (unsigned c = 0; c < 3; c++) {
         same = same && near(s_short.texcoords[i][c], s_general.texcoords[i][c]);
      }
   }
   GX_CHECK(same);
}

/* VCD: position bits 9-10, normal 11-12, colours 13-16; VAT A: xyz float is
 * 9, float normal 4 << 10, RGBA8 5 << 14 (with alpha 1 << 13), coordinate 0
 * s, t float 9 << 21. */
#define POS_CLR 0x2200u
#define FORMATS (9u | (1u << 13) | (5u << 14) | (9u << 21))
#define TEX_2X4 (5u << 7) /* regular, from TEX0 */
#define TEX_3X4 (TEX_2X4 | 2u)

GX_TEST(vertex_loop_agrees_with_the_general_path)
{
   const setup cases[] = {
      { POS_CLR, 0, FORMATS, 1, 1, 1, 0, 0, false, false, true },
      { POS_CLR, 1, FORMATS, 1, 1, 1, 1, TEX_2X4, false, true, true },
      { POS_CLR, 1, FORMATS, 1, 1, 1, 1, TEX_2X4, true, true, true },
      { POS_CLR, 1, FORMATS, 1, 1, 1, 1, TEX_3X4, false, false, true },
      { POS_CLR, 1, FORMATS, 1, 1, 1, 1, TEX_3X4, true, true, true },
      /* Position with x and y only. */
      { POS_CLR, 1, FORMATS & ~1u, 1, 1, 1, 1, TEX_2X4, false, true, true },
      /* Colour from the register, alpha from the vertex; and reversed. */
      { POS_CLR, 0, FORMATS, 1, 0, 1, 0, 0, false, true, true },
      { POS_CLR, 0, FORMATS, 1, 1, 0, 0, 0, false, true, true },
      /* No colour in the vertex, and no channel. */
      { 0x200u, 1, FORMATS, 1, 1, 0, 1, TEX_2X4, false, true, true },
      { POS_CLR, 0, FORMATS, 0, 1, 1, 0, 0, false, true, true },
   };
   for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      compare(&cases[i]);
   }
}

GX_TEST(vertex_loop_leaves_other_draws_to_the_general_path)
{
   const setup cases[] = {
      /* Lit, a second channel, a normal, a colour texgen's neighbour: a
       * coordinate made from the position, and one the vertex lacks. */
      { POS_CLR, 0, FORMATS, 1, 3, 1, 0, 0, false, true, false },
      { POS_CLR, 0, FORMATS, 2, 1, 1, 0, 0, false, true, false },
      { POS_CLR | 0x800u, 0, FORMATS | (4u << 10), 1, 1, 1, 0, 0, false, true, false },
      { POS_CLR, 1, FORMATS, 1, 1, 1, 1, 4u, false, true, false },
      { POS_CLR, 0, FORMATS, 1, 1, 1, 1, TEX_2X4, false, true, false },
   };
   for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      compare(&cases[i]);
   }
}
