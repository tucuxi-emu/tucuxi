/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Vertex batches against the general path: the same draws go through both, and
 * the frames must agree. */
#include "test.h"

#include <math.h>
#include <string.h>

#include "gx/draw.h"
#include "gx/vertex_batch.h"

#define VERTICES 37u /* more than two batches, and not a multiple */
#define MEMORY 0x20000u
#define ARRAY 0x1000u /* bytes between arrays */

/* CP registers. */
#define VCD_LO 0x50u
#define VCD_HI 0x60u
#define VAT_A 0x70u
#define VAT_B 0x80u
#define ARRAY_BASE 0xA0u
#define ARRAY_STRIDE 0xB0u

/* VCD fields: how an attribute comes. */
#define NONE 0u
#define DIRECT 1u
#define INDEX8 2u
#define INDEX16 3u

/* Number formats. */
#define U8 0u
#define S8 1u
#define U16 2u
#define S16 3u
#define F32 4u

/* Texture generators: input row, three numbers in, three out. */
#define FROM_GEOMETRY 0u
#define FROM_NORMAL (1u << 7)
#define FROM_TEX(n) ((5u + (n)) << 7)
#define ABC1 4u
#define STQ 2u
#define NORMALIZE 0x100u

static gx_frame s_batch;
static gx_frame s_general;
static uint8_t s_memory[MEMORY];
static uint32_t s_random = 1;

typedef struct setup
{
   bool matrix_index;
   unsigned pos, pos_format, pos_three;
   unsigned nrm, nrm_format;
   unsigned clr, clr_format;
   unsigned tex, tex_format, tex_two; /* TEX0 and TEX1 alike */
   bool dequantize;
   unsigned channels;
   uint32_t control;
   unsigned texgens;
   bool dual;
   uint32_t info[8];
   uint32_t post[8];
} setup;

static uint32_t
random_bits(void)
{
   s_random = s_random * 1103515245u + 12345u;
   return (s_random >> 16) & 0x7FFFu;
}

static float
number(void)
{
   return (float) random_bits() / 8192.0f - 2.0f;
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

static void
xf(gx_frame_builder *builder, uint32_t address, uint32_t word)
{
   uint8_t bytes[4];
   put(bytes, word);
   gx_frame_builder_on_xf(builder, (uint16_t) address, bytes, 1);
}

static const uint8_t *
read_memory(void *user, uint32_t address, uint32_t size)
{
   (void) user;
   return address <= MEMORY && size <= MEMORY - address ? s_memory + address : NULL;
}

static unsigned
bytes_of(unsigned format)
{
   return format <= S8 ? 1u : format <= S16 ? 2u : 4u;
}

/* One attribute of a vertex in the stream: an index, or numbers. */
static uint8_t *
put_attribute(uint8_t *at, unsigned source, unsigned format, unsigned components)
{
   if (source == INDEX8) {
      *at++ = (uint8_t) (random_bits() % 200u);
   } else if (source == INDEX16) {
      const uint32_t index = random_bits() % 200u;
      *at++ = (uint8_t) (index >> 8);
      *at++ = (uint8_t) index;
   } else if (source == DIRECT) {
      for (unsigned c = 0; c < components; c++) {
         uint8_t word[4];
         put(word, format == F32 ? bits(number()) : random_bits() * 0x20001u);
         memcpy(at, word, bytes_of(format));
         at += bytes_of(format);
      }
   }
   return at;
}

static bool
draw(const setup *s, bool general, gx_frame *frame, uint32_t base, uint64_t *general_vertices)
{
   static gx_fifo_decoder decoder;
   static gx_frame_builder builder;
   static uint8_t stream[1 + VERTICES * 64u];
   gx_fifo_callbacks callbacks;
   memset(&callbacks, 0, sizeof(callbacks));
   gx_fifo_decoder_init(&decoder, &callbacks);
   gx_frame_builder_init(&builder, &decoder, frame);
   gx_frame_builder_set_memory(&builder, read_memory, NULL);
   builder.general_only = general;
   gx_cp_state *cp = &decoder.cp;
   gx_cp_load(cp, VCD_LO, (uint32_t) s->matrix_index | (s->pos << 9) | (s->nrm << 11) |
                             (s->clr << 13));
   gx_cp_load(cp, VCD_HI, s->tex | (s->tex << 2));
   /* Shifts that leave numbers of a few units: 11 for the position's, 12 for
    * the coordinates'. */
   gx_cp_load(cp, VAT_A, s->pos_three | (s->pos_format << 1) | (11u << 4) |
                            (s->nrm_format << 10) | (1u << 13) | (s->clr_format << 14) |
                            (s->tex_two << 21) | (s->tex_format << 22) | (12u << 25) |
                            ((uint32_t) s->dequantize << 30));
   gx_cp_load(cp, VAT_B, s->tex_two | (s->tex_format << 1) | (12u << 4));
   for (unsigned a = 0; a < 6u; a++) {
      gx_cp_load(cp, (uint8_t) (ARRAY_BASE + a), base + a * ARRAY);
      gx_cp_load(cp, (uint8_t) (ARRAY_STRIDE + a), 16u + 4u * (a % 2u));
   }
   gx_cp_load(cp, 0x30, 3u);

   s_random = 7;
   for (uint32_t i = 0; i < MEMORY; i += 4) {
      put(s_memory + i, bits(number()));
   }
   for (unsigned i = 0; i < 0x100u; i++) {
      xf(&builder, i, bits(number()));
      xf(&builder, 0x500u + i, bits(number()));
   }
   xf(&builder, 0x1018, 3u | (6u << 6) | (9u << 12) | (6u << 18) | (12u << 24));
   xf(&builder, 0x1019, 15u | (18u << 6) | (6u << 12) | (21u << 18));
   for (unsigned i = 0; i < 6; i++) {
      xf(&builder, 0x1020u + i, bits(number()));
   }
   xf(&builder, 0x1026, 0);
   xf(&builder, 0x1009, s->channels);
   xf(&builder, 0x100C, 0x12345678u);
   xf(&builder, 0x100E, s->control);
   xf(&builder, 0x1010, s->control);
   xf(&builder, 0x103F, s->texgens);
   xf(&builder, 0x1012, s->dual);
   for (unsigned t = 0; t < s->texgens; t++) {
      xf(&builder, 0x1040u + t, s->info[t]);
      xf(&builder, 0x1050u + t, s->post[t]);
   }

   uint8_t *at = stream + 1; /* an odd address, as after a draw command */
   for (uint32_t i = 0; i < VERTICES; i++) {
      if (s->matrix_index) {
         *at++ = (uint8_t) (random_bits() % 3u * 3u);
      }
      at = put_attribute(at, s->pos, s->pos_format, 2u + s->pos_three);
      at = put_attribute(at, s->nrm, s->nrm_format, 3);
      static const uint8_t color_bytes[6] = { 2, 3, 4, 2, 3, 4 };
      at = put_attribute(at, s->clr, U8, color_bytes[s->clr_format]);
      at = put_attribute(at, s->tex, s->tex_format, 1u + s->tex_two);
      at = put_attribute(at, s->tex, s->tex_format, 1u + s->tex_two);
   }
   const gx_primitive_command command = {
      .primitive = GX_PRIMITIVE_TRIANGLE_STRIP,
      .vat = 0,
      .count = VERTICES,
      .vertex_size = gx_cp_vertex_size(cp, 0),
   };
   GX_CHECK(command.vertex_size * VERTICES == (uint32_t) (at - stream - 1));
   gx_frame_builder_on_primitive(&builder, &command, stream + 1);
   *general_vertices = builder.general_vertices;
   return frame->draw_count == 1u;
}

static bool
near(float a, float b)
{
   return fabsf(a - b) <= 1e-3f * (1.0f + fabsf(a));
}

/* Draw both ways; false if the frames differ. */
static bool
agrees(const setup *s, bool fits)
{
   uint64_t general = 0;
   if (!draw(s, false, &s_batch, 0x1000u, &general) || general != (fits ? 0u : VERTICES) ||
       !draw(s, true, &s_general, 0x1000u, &general) || general != VERTICES) {
      return false;
   }
   bool same = s_batch.vertex_count == VERTICES && s_general.vertex_count == VERTICES &&
               s_batch.texcoord_count == VERTICES * s->texgens &&
               s_general.texcoord_count == s_batch.texcoord_count &&
               s_batch.flags == s_general.flags;
   for (uint32_t i = 0; i < VERTICES; i++) {
      const gx_frame_vertex *a = &s_batch.vertices[i];
      const gx_frame_vertex *b = &s_general.vertices[i];
      for (unsigned c = 0; c < 4; c++) {
         same = same && near(a->position[c], b->position[c]);
      }
      same = same && memcmp(a->color, b->color, 4) == 0 && memcmp(a->color1, b->color1, 4) == 0;
   }
   for (uint32_t i = 0; same && i < s_batch.texcoord_count; i++) {
      for (unsigned c = 0; c < 3; c++) {
         same = same && near(s_batch.texcoords[i][c], s_general.texcoords[i][c]);
      }
   }
   return same;
}

/* Reflections of a mesh in arrays, as a WiiWare title draws them. */
static const setup s_mesh = {
   .pos = INDEX16, .pos_format = F32, .pos_three = 1,
   .nrm = INDEX16, .nrm_format = F32,
   .tex = INDEX16, .tex_format = S16, .tex_two = 1,
   .dequantize = true,
   .texgens = 6, .dual = true,
   .info = { FROM_TEX(0), FROM_NORMAL | ABC1 | STQ, FROM_TEX(1) | STQ,
             FROM_NORMAL | ABC1 | STQ, FROM_NORMAL | ABC1 | STQ, FROM_GEOMETRY | ABC1 | STQ },
   .post = { 61, NORMALIZE | 0, NORMALIZE | 4, NORMALIZE | 8, NORMALIZE | 12, 16 },
};

GX_TEST(vertex_batch_takes_indexed_meshes_with_reflections)
{
   setup s = s_mesh;
   GX_CHECK(agrees(&s, true));
   s.nrm_format = S8;
   GX_CHECK(agrees(&s, true));
   s.matrix_index = true;
   GX_CHECK(agrees(&s, true));
}

GX_TEST(vertex_batch_takes_colours_and_what_a_vertex_lacks)
{
   setup s = { .pos = INDEX8, .pos_format = S16, .clr = INDEX16, .clr_format = 5, .tex = INDEX8,
               .tex_format = S16, .tex_two = 1, .channels = 1, .control = 1,
               .texgens = 1, .dual = true, .info = { FROM_TEX(0) | ABC1 }, .post = { 61 } };
   GX_CHECK(agrees(&s, true));
   s.control = 0; /* the register's */
   GX_CHECK(agrees(&s, true));
   s.control = 1;
   s.clr = NONE; /* white */
   GX_CHECK(agrees(&s, true));
   s.info[0] = FROM_TEX(4);
   GX_CHECK(agrees(&s, true));
   s.info[0] = FROM_NORMAL | ABC1 | STQ;
   GX_CHECK(agrees(&s, true));
}

GX_TEST(vertex_batch_agrees_for_every_format)
{
   static const unsigned sources[] = { DIRECT, INDEX8, INDEX16 };
   unsigned wrong = 0;
   for (unsigned format = U8; format <= F32; format++) {
      for (unsigned i = 0; i < 3; i++) {
         for (unsigned variant = 0; variant < 4; variant++) {
            setup s = s_mesh;
            s.pos = s.tex = sources[i];
            s.clr = sources[(i + 1u) % 3u];
            s.clr_format = (format + variant) % 6u;
            s.nrm = sources[(i + 2u) % 3u];
            s.pos_format = s.tex_format = format;
            s.nrm_format = format == U8 || format == U16 ? format + 1u : format;
            s.pos_three = variant & 1u;
            s.tex_two = (variant >> 1) & 1u;
            s.dequantize = (variant & 1u) != 0;
            s.dual = variant != 2;
            s.channels = 1;
            s.control = 1;
            wrong += !agrees(&s, true);
         }
      }
   }
   GX_CHECK(wrong == 0);
}

GX_TEST(vertex_batch_leaves_other_draws_to_the_general_path)
{
   setup s = s_mesh;
   s.channels = 1;
   s.control = 2; /* lit, by no light */
   GX_CHECK(agrees(&s, false));
   s = s_mesh;
   s.info[1] = 2u << 4; /* a coordinate made from a colour */
   GX_CHECK(agrees(&s, false));
}

GX_TEST(vertex_batch_drops_a_draw_whose_array_is_not_in_memory)
{
   uint64_t general = 0;
   GX_CHECK(!draw(&s_mesh, false, &s_batch, MEMORY - 0x100u, &general));
   GX_CHECK(s_batch.dropped_draws == 1u && s_batch.vertex_count == 0);
   GX_CHECK(s_batch.texcoord_count == 0 && general == VERTICES);
}
