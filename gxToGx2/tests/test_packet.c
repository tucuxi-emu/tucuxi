/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <math.h>
#include <string.h>

#include "gx/draw.h"

/* A small GX command stream writer. */
typedef struct stream
{
   uint8_t bytes[1024];
   uint32_t length;
} stream;

static void
put_u8(stream *s, uint8_t value)
{
   s->bytes[s->length++] = value;
}

static void
put_be32(stream *s, uint32_t value)
{
   put_u8(s, (uint8_t) (value >> 24));
   put_u8(s, (uint8_t) (value >> 16));
   put_u8(s, (uint8_t) (value >> 8));
   put_u8(s, (uint8_t) value);
}

static void
put_float(stream *s, float value)
{
   uint32_t bits;
   memcpy(&bits, &value, sizeof(bits));
   put_be32(s, bits);
}

static void
put_cp(stream *s, uint8_t command, uint32_t value)
{
   put_u8(s, 0x08);
   put_u8(s, command);
   put_be32(s, value);
}

/* XF load: 0x10, (count - 1) << 16 | address, then the words. */
static void
put_xf(stream *s, uint16_t address, const float *values, unsigned count)
{
   put_u8(s, 0x10);
   put_be32(s, ((uint32_t) (count - 1u) << 16) | address);
   for (unsigned i = 0; i < count; i++) {
      put_float(s, values[i]);
   }
}

static void
put_xf_word(stream *s, uint16_t address, uint32_t value)
{
   put_u8(s, 0x10);
   put_be32(s, address);
   put_be32(s, value);
}

/* One colour channel that passes the vertex colour on, as libogc sets it. */
static void
put_vertex_color_channel(stream *s)
{
   put_xf_word(s, 0x1009, 1u);
   put_xf_word(s, 0x100E, 1u);
   put_xf_word(s, 0x1010, 1u);
}

/* VAT 0 with direct float XYZ position and direct RGBA8 colour 0. */
static void
put_pos_color_format(stream *s)
{
   put_cp(s, 0x50, 0x00002200u); /* VCD_LO: POS direct, CLR0 direct */
   put_cp(s, 0x70, 0x00016009u); /* VAT A: POS XYZ F32, CLR0 RGBA8888 */
   put_vertex_color_channel(s);
}

static void
put_identity_matrix(stream *s, uint16_t row)
{
   const float identity[12] = {
      1, 0, 0, 0,
      0, 1, 0, 0,
      0, 0, 1, 0,
   };
   put_xf(s, (uint16_t) (row * 4u), identity, 12);
}

/* libogc guOrtho(t, b, l, r, n, f) as GX_SetProjection loads it. */
static void
put_ortho(stream *s, float t, float b, float l, float r, float n, float f)
{
   const float params[6] = {
      2.0f / (r - l), -(r + l) / (r - l),
      2.0f / (t - b), -(t + b) / (t - b),
      -1.0f / (f - n), -f / (f - n),
   };
   put_xf(s, 0x1020, params, 6);
   put_xf_word(s, 0x1026, 1u);
}

/* libogc GX_SetViewport(x, y, w, h, near, far). */
static void
put_viewport_range(stream *s, float x, float y, float w, float h, float n, float f)
{
   const float params[6] = {
      w * 0.5f, -h * 0.5f, (f - n) * 16777215.0f,
      x + w * 0.5f + 342.0f, y + h * 0.5f + 342.0f, f * 16777215.0f,
   };
   put_xf(s, 0x101A, params, 6);
}

static void
put_viewport(stream *s, float x, float y, float w, float h)
{
   put_viewport_range(s, x, y, w, h, 0.0f, 1.0f);
}

static void
put_triangle(stream *s, const float positions[3][3])
{
   put_u8(s, 0x90); /* triangles, VAT 0 */
   put_u8(s, 0x00);
   put_u8(s, 0x03);
   for (unsigned i = 0; i < 3; i++) {
      for (unsigned j = 0; j < 3; j++) {
         put_float(s, positions[i][j]);
      }
      put_u8(s, (uint8_t) (i == 0 ? 255 : 0));
      put_u8(s, (uint8_t) (i == 1 ? 255 : 0));
      put_u8(s, (uint8_t) (i == 2 ? 255 : 0));
      put_u8(s, 255);
   }
}

static gx_frame s_frame;

static void
decode(gx_frame_builder *builder, gx_fifo_decoder *decoder, const stream *s)
{
   gx_fifo_callbacks callbacks;
   memset(&callbacks, 0, sizeof(callbacks));
   callbacks.user = builder;
   callbacks.on_xf = gx_frame_builder_on_xf;
   callbacks.on_primitive = gx_frame_builder_on_primitive;
   GX_CHECK(gx_fifo_decoder_init(decoder, &callbacks));
   GX_CHECK(gx_frame_builder_init(builder, decoder, &s_frame));
   GX_CHECK(gx_fifo_decode(decoder, s->bytes, s->length) == GX_FIFO_OK);
}

static bool
near(float a, float b)
{
   return fabsf(a - b) < 1e-4f;
}

GX_TEST(frame_transforms_through_ortho_and_viewport)
{
   /* The 2D setup most homebrew uses: a 640x480 pixel ortho projection and
    * a 640x480 viewport in a 640x528 EFB. */
   stream s = { .length = 0 };
   put_pos_color_format(&s);
   put_identity_matrix(&s, 0);
   put_ortho(&s, 0, 480, 0, 640, 0, 300);
   put_viewport(&s, 0, 0, 640, 480);
   const float positions[3][3] = {
      { 320.0f, 0.0f, 0.0f },
      { 0.0f, 480.0f, 0.0f },
      { 640.0f, 480.0f, -150.0f },
   };
   put_triangle(&s, positions);

   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   decode(&builder, &decoder, &s);

   GX_CHECK(s_frame.draw_count == 1u);
   GX_CHECK(s_frame.vertex_count == 3u);
   GX_CHECK(s_frame.flags == 0u);
   GX_CHECK(s_frame.draws[0].primitive == GX_PRIMITIVE_TRIANGLES);
   /* Pixel (320, 0) is the top centre of the EFB. */
   GX_CHECK(near(s_frame.vertices[0].position[0], 0.0f));
   GX_CHECK(near(s_frame.vertices[0].position[1], 1.0f));
   GX_CHECK(near(s_frame.vertices[0].position[3], 1.0f));
   /* Pixel (0, 480) is 480/528 of the way down the EFB. */
   GX_CHECK(near(s_frame.vertices[1].position[0], -1.0f));
   GX_CHECK(near(s_frame.vertices[1].position[1], 1.0f - 2.0f * 480.0f / 528.0f));
   /* Depth: z = 0 is the near plane (-w), z = -150 is half way. */
   GX_CHECK(near(s_frame.vertices[0].position[2], -1.0f));
   GX_CHECK(near(s_frame.vertices[2].position[2], 0.0f));
   GX_CHECK(s_frame.vertices[0].color[0] == 255u);
   GX_CHECK(s_frame.vertices[1].color[1] == 255u);
   GX_CHECK(s_frame.vertices[2].color[2] == 255u);
   GX_CHECK(s_frame.vertices[2].color[3] == 255u);
}

GX_TEST(frame_transforms_through_perspective_and_matrix)
{
   stream s = { .length = 0 };
   put_pos_color_format(&s);
   /* Position matrix 1 (row 3): translate by (0, 0, -2). */
   const float translate[12] = {
      1, 0, 0, 0,
      0, 1, 0, 0,
      0, 0, 1, -2,
   };
   put_xf(&s, 3u * 4u, translate, 12);
   put_cp(&s, 0x30, 3u); /* MATINDEX_A: position matrix row 3 */
   /* guPerspective(90 degrees, aspect 1, near 1, far 3). */
   const float persp[6] = { 1.0f, 0.0f, 1.0f, 0.0f, -0.5f, -1.5f };
   put_xf(&s, 0x1020, persp, 6);
   put_xf_word(&s, 0x1026, 0u);
   put_viewport(&s, 0, 0, 640, 528);
   const float positions[3][3] = {
      { 1.0f, 1.0f, 0.0f },
      { 0.0f, 0.0f, 1.0f },
      { 0.0f, 0.0f, -1.0f },
   };
   put_triangle(&s, positions);

   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   decode(&builder, &decoder, &s);

   GX_CHECK(s_frame.draw_count == 1u);
   /* View-space z = -2: w = 2, so (1, 1) lands at NDC (0.5, 0.5). */
   GX_CHECK(near(s_frame.vertices[0].position[3], 2.0f));
   GX_CHECK(near(s_frame.vertices[0].position[0] / s_frame.vertices[0].position[3], 0.5f));
   GX_CHECK(near(s_frame.vertices[0].position[1] / s_frame.vertices[0].position[3], 0.5f));
   /* View z = -1 is the near plane, z = -3 the far plane. */
   GX_CHECK(near(s_frame.vertices[1].position[2] / s_frame.vertices[1].position[3], -1.0f));
   GX_CHECK(near(s_frame.vertices[2].position[2] / s_frame.vertices[2].position[3], 1.0f));
}

GX_TEST(frame_lights_vertices_from_the_command_stream)
{
   /* A light 10 in front of a surface that a normal matrix turns towards
    * it; changing the light's colour between two draws must show. */
   stream s = { .length = 0 };
   put_identity_matrix(&s, 0);
   put_ortho(&s, 1, -1, -1, 1, 0, 1);
   put_cp(&s, 0x50, 0x00000A00u); /* POS and NRM direct */
   put_cp(&s, 0x70, 0x00001009u); /* POS XYZ F32, NRM F32 */
   const float turn[9] = { 0, 0, 0, 0, 0, 0, 5, 0, 0 };
   put_xf(&s, 0x0400, turn, 9);
   const float light[12] = { 1, 0, 0, 1, 0, 0, 0, 0, 10, 0, 0, 0 };
   put_xf(&s, 0x0604, light, 12);
   put_xf_word(&s, 0x1009, 1u);
   put_xf_word(&s, 0x100C, 0xFFFFFFFFu);
   put_xf_word(&s, 0x100E, 0x106u); /* lit by light 0, diffuse clamp */
   for (unsigned draw = 0; draw < 2; draw++) {
      put_xf_word(&s, 0x0603, draw ? 0x00C80000u : 0xC8000000u);
      put_u8(&s, 0xB8); /* points */
      put_u8(&s, 0x00);
      put_u8(&s, 0x01);
      const float vertex[6] = { 0, 0, 0, 1, 0, 0 };
      for (unsigned i = 0; i < 6; i++) {
         put_float(&s, vertex[i]);
      }
   }
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   decode(&builder, &decoder, &s);
   GX_CHECK(s_frame.vertex_count == 2u);
   GX_CHECK(s_frame.dropped_draws == 0u);
   GX_CHECK(s_frame.vertices[0].color[0] == (255u * 201u >> 8));
   GX_CHECK(s_frame.vertices[0].color[1] == 0u);
   GX_CHECK(s_frame.vertices[1].color[0] == 0u);
   GX_CHECK(s_frame.vertices[1].color[1] == (255u * 201u >> 8));
   GX_CHECK(s_frame.vertices[0].color[3] == 255u);
   GX_CHECK(s_frame.vertices[0].color1[0] == 0u);
}

GX_TEST(frame_carries_two_vertex_colors_and_a_lone_second_one)
{
   for (unsigned lone = 0; lone < 2; lone++) {
      stream s = { .length = 0 };
      put_vertex_color_channel(&s);
      put_xf_word(&s, 0x1009, 2u);
      put_xf_word(&s, 0x100F, 1u);
      put_xf_word(&s, 0x1011, 1u);
      put_cp(&s, 0x50, lone ? 0x00008200u : 0x0000A200u);
      put_cp(&s, 0x70, 0x00016009u | (5u << 18));
      put_u8(&s, 0xB8);
      put_u8(&s, 0x00);
      put_u8(&s, 0x01);
      for (unsigned i = 0; i < 3; i++) {
         put_float(&s, 0.0f);
      }
      if (!lone) {
         put_be32(&s, 0x01020304u);
      }
      put_be32(&s, 0x05060708u);
      gx_fifo_decoder decoder;
      gx_frame_builder builder;
      decode(&builder, &decoder, &s);
      const gx_frame_vertex *v = &s_frame.vertices[0];
      GX_CHECK(v->color[0] == (lone ? 5u : 1u) && v->color[3] == (lone ? 8u : 4u));
      GX_CHECK(v->color1[0] == (lone ? 255u : 5u) && v->color1[3] == (lone ? 255u : 8u));
   }
}

/* The depth (0 near, 1 far) of a triangle's three corners, drawn at eye depths
 * 0 (the near plane), 1/2 and 1 (the far plane) through a viewport's range. */
static void
range_depths(float n, float f, float depth[3])
{
   stream s = { 0 };
   put_pos_color_format(&s);
   put_identity_matrix(&s, 0);
   put_ortho(&s, 1, -1, -1, 1, 0, 1);
   put_viewport_range(&s, 0, 0, 640, 528, n, f);
   const float positions[3][3] = { { 0, 0, 0 }, { 1, 0, -0.5f }, { 0, 1, -1 } };
   put_triangle(&s, positions);
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   decode(&builder, &decoder, &s);
   for (unsigned i = 0; i < 3; i++) {
      const float *p = s_frame.vertices[i].position;
      /* What GX2 makes of clip space: [-w, w] to [0, 1], clipped outside. */
      depth[i] = p[2] > p[3] || p[2] < -p[3] ? -1.0f : (p[2] / p[3] + 1.0f) * 0.5f;
   }
}

static bool
depths_are(float n, float f, float a, float b, float c)
{
   float depth[3];
   range_depths(n, f, depth);
   return fabsf(depth[0] - a) < 1e-6f && fabsf(depth[1] - b) < 1e-6f &&
          fabsf(depth[2] - c) < 1e-6f;
}

GX_TEST(frame_applies_the_viewport_depth_range)
{
   GX_CHECK(depths_are(0.0f, 1.0f, 0.0f, 0.5f, 1.0f));
   /* A part of the range, for a layer in front or behind. */
   GX_CHECK(depths_are(0.25f, 0.75f, 0.25f, 0.5f, 0.75f));
   GX_CHECK(depths_are(1.0f, 0.0f, 1.0f, 0.5f, 0.0f));
   /* All at the back: how a title resets the depth with a rectangle. The far
    * plane itself must not be clipped away. */
   GX_CHECK(depths_are(1.0f, 1.0f, 1.0f, 1.0f, 1.0f));
   GX_CHECK(depths_are(0.0f, 0.0f, 0.0f, 0.0f, 0.0f));
   /* Rounded up past the last depth, as 2^24 would be. */
   GX_CHECK(depths_are(0.0f, 16777216.0f / 16777215.0f, 0.0f, 0.5f, 1.0f));
}

GX_TEST(frame_maps_partial_viewport_into_efb)
{
   /* Identity ortho in a viewport covering the EFB's right half. */
   stream s = { .length = 0 };
   put_pos_color_format(&s);
   put_identity_matrix(&s, 0);
   put_ortho(&s, 1, -1, -1, 1, 0, 1);
   put_viewport(&s, 320, 0, 320, 528);
   const float positions[3][3] = {
      { -1.0f, 1.0f, 0.0f },
      { 1.0f, -1.0f, 0.0f },
      { 0.0f, 0.0f, 0.0f },
   };
   put_triangle(&s, positions);

   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   decode(&builder, &decoder, &s);

   GX_CHECK(near(s_frame.vertices[0].position[0], 0.0f));
   GX_CHECK(near(s_frame.vertices[0].position[1], 1.0f));
   GX_CHECK(near(s_frame.vertices[1].position[0], 1.0f));
   GX_CHECK(near(s_frame.vertices[1].position[1], -1.0f));
   GX_CHECK(near(s_frame.vertices[2].position[0], 0.5f));
}

/* FCE Ultra RX draws a space as a quad with no size, and a texture with none
 * either, which the registers can only describe as 1024 x 1024. */
GX_TEST(frame_leaves_out_shapes_without_a_size)
{
   stream s = { .length = 0 };
   gx_fifo_decoder decoder;
   gx_frame_builder builder;

   put_pos_color_format(&s);
   put_identity_matrix(&s, 0);
   put_ortho(&s, 0, 480, 0, 640, 0, 1);
   put_viewport(&s, 0, 0, 640, 480);
   const float point[3][3] = { { 5, 6, 0 }, { 5, 6, 0 }, { 5, 6, 0 } };
   const float line[3][3] = { { 5, 6, 0 }, { 5, 6, 0 }, { 9, 6, 0 } };
   put_triangle(&s, line);
   put_triangle(&s, point);

   decode(&builder, &decoder, &s);
   GX_CHECK(s_frame.draw_count == 1u);
   GX_CHECK(s_frame.vertex_count == 3u);
   GX_CHECK(s_frame.state_count == 1u);
   GX_CHECK(s_frame.dropped_draws == 0u);
}

/* A program may clear the screen and have nothing to show yet. The device takes
 * a frame without draws for no frame at all, and keeps the last picture. */
GX_TEST(frame_keeps_a_lone_shape_without_a_size)
{
   stream s = { .length = 0 };
   gx_fifo_decoder decoder;
   gx_frame_builder builder;

   put_pos_color_format(&s);
   put_identity_matrix(&s, 0);
   put_ortho(&s, 0, 480, 0, 640, 0, 1);
   const float point[3][3] = { { 5, 6, 0 }, { 5, 6, 0 }, { 5, 6, 0 } };
   put_triangle(&s, point);

   decode(&builder, &decoder, &s);
   GX_CHECK(s_frame.draw_count == 1u);
}

GX_TEST(frame_flags_draws_without_projection)
{
   stream s = { .length = 0 };
   put_pos_color_format(&s);
   const float positions[3][3] = {
      { 320.0f, 80.0f, 0.0f },
      { 80.0f, 400.0f, 0.0f },
      { 560.0f, 400.0f, 0.0f },
   };
   put_triangle(&s, positions);

   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   decode(&builder, &decoder, &s);

   GX_CHECK(s_frame.draw_count == 1u);
   GX_CHECK(s_frame.flags & GX_FRAME_FLAG_UNTRANSFORMED);
   GX_CHECK(s_frame.vertices[0].position[0] == 320.0f);
   GX_CHECK(s_frame.vertices[0].position[3] == 1.0f);
}

GX_TEST(frame_collects_several_primitives_and_drops_indexed)
{
   stream s = { .length = 0 };
   put_pos_color_format(&s);
   put_identity_matrix(&s, 0);
   put_ortho(&s, 1, -1, -1, 1, 0, 1);
   const float positions[3][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 } };
   put_triangle(&s, positions);
   put_triangle(&s, positions);
   /* Same layout, but position indexed by an 8-bit index: dropped. */
   put_cp(&s, 0x50, 0x00002400u);
   put_u8(&s, 0x90);
   put_u8(&s, 0x00);
   put_u8(&s, 0x01);
   put_u8(&s, 0x00); /* position index */
   put_be32(&s, 0xFFFFFFFFu); /* colour */

   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   decode(&builder, &decoder, &s);

   /* The two triangles share a state, so they are collected as one draw. */
   GX_CHECK(s_frame.draw_count == 1u);
   GX_CHECK(s_frame.vertex_count == 6u);
   GX_CHECK(s_frame.draws[0].first == 0u);
   GX_CHECK(s_frame.draws[0].count == 6u);
   GX_CHECK(s_frame.dropped_draws == 1u);
   GX_CHECK(builder.last_error == GX_VERTEX_INDEXED);
}

/* A frame with two states and two texture coordinates per vertex. */
static void
fill_round_trip_frame(gx_frame *frame)
{
   gx_frame_clear(frame);
   frame->draw_count = 2;
   frame->vertex_count = 4;
   frame->state_count = 2;
   frame->flags = GX_FRAME_FLAG_UNTRANSFORMED;
   frame->draws[0] = (gx_frame_draw) { GX_PRIMITIVE_TRIANGLES, 0, 3, 0, 0 };
   frame->draws[1] = (gx_frame_draw) { GX_PRIMITIVE_POINTS, 3, 1, 1, 6 };
   memset(frame->states, 0, 2 * sizeof(frame->states[0]));
   gx_draw_state *state = &frame->states[0];
   state->scissor = (gx_scissor) { 300, 7, 340, 521 };
   state->sizes = (gx_sizes) { 12, 255 };
   state->dst_alpha = (gx_dst_alpha) { true, 0x5A };
   state->fog.range[5] = 0x123456;
   state->fog.a = 0xABCDE;
   state->fog.color = 0x102030;
   state->z_texture = (gx_z_texture) { 2, 1, true, 0xFEDCBA };
   state->gen.texgens = 2;
   state->gen.tev_stages = 2;
   state->gen.cull_mode = 2;
   state->texcoords = 2;
   state->texmaps = 0x02;
   state->stages[1].texture_enabled = true;
   state->stages[1].texmap = 1;
   state->stages[1].texcoord = 1;
   state->stages[1].color.d = 8;
   state->stages[1].alpha.clamp = true;
   state->maps[1].address = 0x00123400u;
   state->maps[1].width = 8;
   state->maps[1].height = 4;
   state->maps[1].format = 9;
   state->maps[1].tlut_offset = 0x40000u;
   state->maps[1].mip_filter = 2;
   state->maps[1].lod_bias = -48;
   state->maps[1].anisotropy = 1;
   state->tev_registers[2][3] = -1024;
   state->tev_konst[3][0] = 255;
   state->swap_tables[1][0] = 3;
   state->blend.blend = true;
   state->blend.source = 4;
   state->blend.destination = 5;
   state->depth.test = true;
   state->depth.func = 3;
   state->alpha.comp1 = 7;
   frame->states[1].gen.tev_stages = 1;
   frame->states[1].texcoords = 1;
   /* Pool: two sets for each vertex of draw 0, one for draw 1's vertex. */
   frame->texcoord_count = 7;
   memset(frame->texcoords, 0, 7 * sizeof(frame->texcoords[0]));
   for (unsigned i = 0; i < 4; i++) {
      float (*sets)[3] = &frame->texcoords[i < 3 ? i * 2u : 6u];
      for (unsigned c = 0; c < 4; c++) {
         frame->vertices[i].position[c] = (float) i - 0.5f * (float) c;
      }
      frame->vertices[i].color[0] = (uint8_t) (i * 40u);
      frame->vertices[i].color[3] = 0x7Fu;
      frame->vertices[i].color1[1] = (uint8_t) (i + 1u);
      sets[0][0] = (float) i * 0.25f;
      if (i < 3) {
         sets[1][2] = 2.0f + (float) i;
      }
   }
}

GX_TEST(frame_serialization_round_trip)
{
   static gx_frame decoded;
   enum {
      SIZE = GX_PACKET_HEADER_SIZE + 2 * GX_PACKET_DRAW_SIZE + 2 * GX_PACKET_STATE_SIZE +
             4 * (GX_PACKET_VERTEX_SIZE + 2 * GX_PACKET_TEXCOORD_SIZE)
   };
   static uint8_t bytes[SIZE];
   size_t written = 0;

   fill_round_trip_frame(&s_frame);
   GX_CHECK(gx_frame_serialized_size(&s_frame) == sizeof(bytes));
   GX_CHECK(gx_frame_serialize(&s_frame, bytes, sizeof(bytes), &written));
   GX_CHECK(written == sizeof(bytes));
   /* Header: version, two states, two texture coordinates per vertex. */
   GX_CHECK(bytes[7] == GX_PACKET_VERSION);
   GX_CHECK(bytes[23] == 2u);
   GX_CHECK(bytes[27] == 2u);
   GX_CHECK(gx_frame_deserialize(&decoded, bytes, written));
   GX_CHECK(decoded.draw_count == 2u);
   GX_CHECK(decoded.vertex_count == 4u);
   GX_CHECK(decoded.state_count == 2u);
   GX_CHECK(decoded.flags == GX_FRAME_FLAG_UNTRANSFORMED);
   GX_CHECK(decoded.draws[1].primitive == GX_PRIMITIVE_POINTS);
   GX_CHECK(decoded.draws[1].first == 3u);
   GX_CHECK(decoded.draws[1].state == 1u);
   GX_CHECK(decoded.vertices[3].position[2] == 2.0f);
   GX_CHECK(decoded.vertices[2].color[0] == 80u);
   GX_CHECK(decoded.vertices[1].color[3] == 0x7Fu);
   GX_CHECK(decoded.vertices[3].color1[1] == 4u);
   /* Each draw keeps the sets its state generates: two for vertices 0-2,
    * one for vertex 3, whose second set is zero in the packet. */
   GX_CHECK(decoded.texcoord_count == 7u);
   uint32_t sets = 0;
   const float *coords = gx_frame_vertex_texcoords(&decoded, 2, &sets);
   GX_CHECK(sets == 2u && coords[0] == 0.5f && coords[5] == 4.0f);
   coords = gx_frame_vertex_texcoords(&decoded, 3, &sets);
   GX_CHECK(sets == 1u && coords[0] == 0.75f);
   const uint8_t *last_set = bytes + SIZE - GX_PACKET_TEXCOORD_SIZE;
   GX_CHECK(last_set[0] == 0u && last_set[8] == 0u && last_set[11] == 0u);

   const gx_draw_state *state = &decoded.states[0];
   GX_CHECK(state->gen.texgens == 2u);
   GX_CHECK(state->gen.cull_mode == 2u);
   GX_CHECK(state->scissor.x == 300u && state->scissor.y == 7u);
   GX_CHECK(state->scissor.width == 340u && state->scissor.height == 521u);
   GX_CHECK(state->sizes.line == 12u && state->sizes.point == 255u);
   GX_CHECK(state->dst_alpha.enable && state->dst_alpha.value == 0x5Au);
   GX_CHECK(state->fog.range[5] == 0x123456u && state->fog.a == 0xABCDEu);
   GX_CHECK(state->fog.color == 0x102030u);
   GX_CHECK(state->z_texture.op == 2u && state->z_texture.type == 1u);
   GX_CHECK(state->z_texture.depth && state->z_texture.bias == 0xFEDCBAu);
   GX_CHECK(state->texmaps == 0x02u);
   GX_CHECK(state->stages[1].texture_enabled);
   GX_CHECK(state->stages[1].texmap == 1u);
   GX_CHECK(state->stages[1].color.d == 8u);
   GX_CHECK(state->stages[1].alpha.clamp);
   GX_CHECK(state->maps[1].address == 0x00123400u);
   GX_CHECK(state->maps[1].height == 4u);
   GX_CHECK(state->maps[1].format == 9u);
   GX_CHECK(state->maps[1].tlut_offset == 0x40000u);
   GX_CHECK(state->maps[1].mip_filter == 2u && state->maps[1].lod_bias == -48);
   GX_CHECK(state->maps[1].anisotropy == 1u);
   GX_CHECK(state->tev_registers[2][3] == -1024);
   GX_CHECK(state->tev_konst[3][0] == 255);
   GX_CHECK(state->swap_tables[1][0] == 3u);
   GX_CHECK(state->blend.blend && state->blend.source == 4u);
   GX_CHECK(state->blend.destination == 5u);
   GX_CHECK(state->depth.test && state->depth.func == 3u);
   GX_CHECK(state->alpha.comp1 == 7u);
   GX_CHECK(decoded.states[1].gen.tev_stages == 1u);

   GX_CHECK(!gx_frame_serialize(&s_frame, bytes, sizeof(bytes) - 1, &written));
   GX_CHECK(!gx_frame_deserialize(&decoded, bytes, written - 1));
}

GX_TEST(frame_deserialize_rejects_malformed_packets)
{
   static gx_frame decoded;
   static uint8_t bytes[GX_PACKET_HEADER_SIZE + 2 * GX_PACKET_DRAW_SIZE +
                        2 * GX_PACKET_STATE_SIZE +
                        4 * (GX_PACKET_VERTEX_SIZE + 2 * GX_PACKET_TEXCOORD_SIZE)];
   static uint8_t copy[sizeof(bytes)];
   size_t written = 0;
   fill_round_trip_frame(&s_frame);
   GX_CHECK(gx_frame_serialize(&s_frame, bytes, sizeof(bytes), &written));
   const size_t draw1 = GX_PACKET_HEADER_SIZE + GX_PACKET_DRAW_SIZE;
   const size_t state0 = GX_PACKET_HEADER_SIZE + 2 * GX_PACKET_DRAW_SIZE;

   /* Version 2 packets are no longer accepted. */
   memcpy(copy, bytes, written);
   copy[7] = 2;
   GX_CHECK(!gx_frame_deserialize(&decoded, copy, written));
   /* A draw reaching past the vertex pool. */
   memcpy(copy, bytes, written);
   copy[draw1 + 11] = 2;
   GX_CHECK(!gx_frame_deserialize(&decoded, copy, written));
   /* A draw naming a missing state. */
   memcpy(copy, bytes, written);
   copy[draw1 + 15] = 2;
   GX_CHECK(!gx_frame_deserialize(&decoded, copy, written));
   /* More texture coordinates per vertex than a frame holds. */
   memcpy(copy, bytes, written);
   copy[27] = GX_FRAME_TEXCOORDS + 1u;
   GX_CHECK(!gx_frame_deserialize(&decoded, copy, written));
   /* A state using more texture coordinates than the packet carries. */
   memcpy(copy, bytes, written);
   copy[state0 + 5] = 3;
   GX_CHECK(!gx_frame_deserialize(&decoded, copy, written));
   /* More than 16 TEV stages. */
   memcpy(copy, bytes, written);
   copy[state0 + 2] = 17;
   GX_CHECK(!gx_frame_deserialize(&decoded, copy, written));
   /* A stage sampling texture map 8. */
   memcpy(copy, bytes, written);
   copy[state0 + 8 + 18 + 2] = 8;
   GX_CHECK(!gx_frame_deserialize(&decoded, copy, written));
}

/* Guest memory for the builder: positions at 0x8000 (index 8), stride 12. */
static uint8_t s_positions[3 * 12];

static const uint8_t *
read_positions(void *user, uint32_t address, uint32_t size)
{
   (void) user;
   if (address < 0x8000u || address - 0x8000u > sizeof(s_positions) ||
       size > sizeof(s_positions) - (address - 0x8000u)) {
      return NULL;
   }
   return &s_positions[address - 0x8000u];
}

static void
store_be_float(uint8_t *p, float value)
{
   uint32_t bits;
   memcpy(&bits, &value, sizeof(bits));
   p[0] = (uint8_t) (bits >> 24);
   p[1] = (uint8_t) (bits >> 16);
   p[2] = (uint8_t) (bits >> 8);
   p[3] = (uint8_t) bits;
}

GX_TEST(frame_builder_resolves_indexed_positions_through_memory)
{
   for (unsigned v = 0; v < 3; v++) {
      store_be_float(&s_positions[v * 12u + 0], (float) v);
      store_be_float(&s_positions[v * 12u + 4], 10.0f + (float) v);
      store_be_float(&s_positions[v * 12u + 8], 0.0f);
   }

   stream s = { .length = 0 };
   put_vertex_color_channel(&s);
   put_cp(&s, 0x50, 0x00002400u); /* POS index8, CLR0 direct */
   put_cp(&s, 0x70, 0x00016009u); /* POS XYZ F32, CLR0 RGBA8888 */
   put_cp(&s, 0xA0, 0x00008000u); /* position array base */
   put_cp(&s, 0xB0, 12u);         /* position array stride */
   put_u8(&s, 0x90);
   put_u8(&s, 0x00);
   put_u8(&s, 0x03);
   for (unsigned v = 0; v < 3; v++) {
      put_u8(&s, (uint8_t) (2u - v)); /* indices 2, 1, 0 */
      put_be32(&s, 0x80402010u);
   }
   /* Index 3 lies past the array: that draw is dropped as unmapped. */
   put_u8(&s, 0x98); /* points */
   put_u8(&s, 0x00);
   put_u8(&s, 0x01);
   put_u8(&s, 0x03);
   put_be32(&s, 0xFFFFFFFFu);

   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_fifo_callbacks callbacks;
   memset(&callbacks, 0, sizeof(callbacks));
   callbacks.user = &builder;
   callbacks.on_xf = gx_frame_builder_on_xf;
   callbacks.on_primitive = gx_frame_builder_on_primitive;
   GX_CHECK(gx_fifo_decoder_init(&decoder, &callbacks));
   GX_CHECK(gx_frame_builder_init(&builder, &decoder, &s_frame));
   gx_frame_builder_set_memory(&builder, read_positions, NULL);
   GX_CHECK(gx_fifo_decode(&decoder, s.bytes, s.length) == GX_FIFO_OK);

   GX_CHECK(s_frame.draw_count == 1u);
   GX_CHECK(s_frame.vertex_count == 3u);
   /* No projection loaded: positions pass through untransformed. */
   GX_CHECK(s_frame.flags == GX_FRAME_FLAG_UNTRANSFORMED);
   GX_CHECK(s_frame.vertices[0].position[0] == 2.0f);
   GX_CHECK(s_frame.vertices[0].position[1] == 12.0f);
   GX_CHECK(s_frame.vertices[2].position[0] == 0.0f);
   GX_CHECK(s_frame.vertices[1].color[0] == 0x80u);
   GX_CHECK(s_frame.vertices[1].color[3] == 0x10u);
   GX_CHECK(s_frame.dropped_draws == 1u);
   GX_CHECK(builder.last_error == GX_VERTEX_UNMAPPED);
}

GX_TEST(frame_builder_shadows_bp_loads)
{
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   GX_CHECK(gx_fifo_decoder_init(&decoder, NULL));
   GX_CHECK(gx_frame_builder_init(&builder, &decoder, &s_frame));
   gx_frame_builder_on_bp(&builder, 0x00, 0x00000C11u); /* 1 texgen, 1 chan, 4 stages */
   gx_gen_mode mode;
   GX_CHECK(gx_bp_gen_mode(&builder.bp, &mode));
   GX_CHECK(mode.texgens == 1u);
   GX_CHECK(mode.color_channels == 1u);
   GX_CHECK(mode.tev_stages == 4u);
}

/* BP load: 0x61, then the register in the top byte and a 24-bit value. */
static void
put_bp(stream *s, uint8_t address, uint32_t value)
{
   put_u8(s, 0x61);
   put_be32(s, ((uint32_t) address << 24) | (value & 0xFFFFFFu));
}

/* A triangle in VAT 0 with direct position, colour and one ST F32 texcoord. */
static void
put_textured_triangle(stream *s, const float texcoords[3][2])
{
   put_u8(s, 0x90);
   put_u8(s, 0x00);
   put_u8(s, 0x03);
   for (unsigned i = 0; i < 3; i++) {
      put_float(s, (float) i);
      put_float(s, 0.0f);
      put_float(s, 0.0f);
      put_be32(s, 0xFFFFFFFFu);
      put_float(s, texcoords[i][0]);
      put_float(s, texcoords[i][1]);
   }
}

GX_TEST(frame_builder_carries_texcoords_and_draw_state)
{
   /* The gx_libogc_textured setup, with register values as libogc writes
    * them: one texgen (GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY), one colour
    * channel, one TEV stage sampling map 0 then map 1, 8x8 RGB5A3 and 8x4
    * CI8 textures, SRCALPHA/INVSRCALPHA blending and a LEQUAL depth test. */
   stream s = { .length = 0 };
   put_cp(&s, 0x50, 0x00002200u); /* VCD_LO: POS, CLR0 direct */
   put_cp(&s, 0x60, 0x00000001u); /* VCD_HI: TEX0 direct */
   put_cp(&s, 0x70, 0x01216009u); /* VAT A: POS XYZ F32, CLR0 RGBA8, TEX0 ST F32 */
   const float identity[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
   put_xf(&s, 60u * 4u, identity, 12);
   put_xf_word(&s, 0x1018, 60u << 6); /* MATINDEX A: TEX0 -> GX_IDENTITY */
   put_xf_word(&s, 0x103F, 1u);       /* one texgen */
   put_xf_word(&s, 0x1040, 5u << 7);  /* ST, AB11, regular, from TEX0 */

   put_bp(&s, 0x00, 0x000011u);       /* GEN_MODE: 1 texgen, 1 channel, 1 stage */
   put_bp(&s, 0x40, 0x000017u);       /* Z mode: test, LEQUAL, update */
   put_bp(&s, 0x41, 0x0004B9u);       /* blend, colour+alpha update, SRCALPHA/INVSRCALPHA */
   put_bp(&s, 0x88, 0x501C07u);       /* map 0: 8x8 RGB5A3 */
   put_bp(&s, 0x94, 0x0091A0u);       /* map 0 at 0x00123400 */
   put_bp(&s, 0x89, 0x900C07u);       /* map 1: 8x4 CI8 */
   put_bp(&s, 0x95, 0x0091C0u);       /* map 1 at 0x00123800 */
   put_bp(&s, 0x28, 0x000040u);       /* stage 0: TEXCOORD0, TEXMAP0, COLOR0A0 */

   const float first[3][2] = { { 0.5f, 0.0f }, { 0.0f, 1.0f }, { 1.0f, 1.0f } };
   put_textured_triangle(&s, first);
   put_textured_triangle(&s, first);  /* same state: joins draw 0 */
   put_bp(&s, 0x28, 0x000041u);       /* stage 0 now samples TEXMAP1 */
   put_textured_triangle(&s, first);

   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_fifo_callbacks callbacks;
   memset(&callbacks, 0, sizeof(callbacks));
   callbacks.user = &builder;
   callbacks.on_xf = gx_frame_builder_on_xf;
   callbacks.on_bp = gx_frame_builder_on_bp;
   callbacks.on_primitive = gx_frame_builder_on_primitive;
   GX_CHECK(gx_fifo_decoder_init(&decoder, &callbacks));
   GX_CHECK(gx_frame_builder_init(&builder, &decoder, &s_frame));
   GX_CHECK(gx_fifo_decode(&decoder, s.bytes, s.length) == GX_FIFO_OK);

   /* The first two triangles share a state and are joined into one draw. */
   GX_CHECK(s_frame.draw_count == 2u);
   GX_CHECK(s_frame.dropped_draws == 0u);
   GX_CHECK(s_frame.state_count == 2u);
   GX_CHECK(s_frame.draws[0].state == 0u && s_frame.draws[0].count == 6u);
   GX_CHECK(s_frame.draws[1].state == 1u && s_frame.draws[1].first == 6u);
   GX_CHECK((s_frame.flags & GX_FRAME_FLAG_TEXGEN_UNSUPPORTED) == 0u);

   for (unsigned i = 0; i < 3; i++) {
      uint32_t sets = 0;
      const float *coords = gx_frame_vertex_texcoords(&s_frame, i, &sets);
      GX_CHECK(sets == 1u);
      GX_CHECK(near(coords[0], first[i][0]));
      GX_CHECK(near(coords[1], first[i][1]));
      GX_CHECK(near(coords[2], 1.0f));
   }
   /* One set per vertex, packed: 3 + 3 for draw 0, 3 for draw 1. */
   GX_CHECK(s_frame.texcoord_count == 9u);
   GX_CHECK(s_frame.draws[1].texcoord_first == 6u);

   const gx_draw_state *a = &s_frame.states[0];
   GX_CHECK(a->gen.texgens == 1u);
   GX_CHECK(a->gen.tev_stages == 1u);
   GX_CHECK(a->texcoords == 1u);
   GX_CHECK(a->texmaps == 0x01u);
   GX_CHECK(a->stages[0].texture_enabled);
   GX_CHECK(a->stages[0].texmap == 0u);
   GX_CHECK(a->maps[0].address == 0x00123400u);
   GX_CHECK(a->maps[0].width == 8u && a->maps[0].height == 8u);
   GX_CHECK(a->maps[0].format == 5u);
   /* Map 1 is set up but unused by this state, so it stays zero. */
   GX_CHECK(a->maps[1].address == 0u);
   GX_CHECK(a->blend.blend);
   GX_CHECK(a->blend.source == 4u && a->blend.destination == 5u);
   GX_CHECK(a->depth.test && a->depth.func == 3u && a->depth.update);

   const gx_draw_state *b = &s_frame.states[1];
   GX_CHECK(b->texmaps == 0x02u);
   GX_CHECK(b->stages[0].texmap == 1u);
   GX_CHECK(b->maps[1].address == 0x00123800u);
   GX_CHECK(b->maps[1].height == 4u && b->maps[1].format == 9u);
   GX_CHECK(b->maps[0].address == 0u);
}

GX_TEST(frame_builder_flags_unsupported_texgens)
{
   stream s = { .length = 0 };
   put_cp(&s, 0x50, 0x00002200u);
   put_cp(&s, 0x60, 0x00000001u);
   put_cp(&s, 0x70, 0x01216009u);
   put_xf_word(&s, 0x103F, 1u);
   put_xf_word(&s, 0x1040, (1u << 4) | (5u << 7)); /* GX_TG_BUMP0: emboss */
   const float coords[3][2] = { { 1, 1 }, { 1, 1 }, { 1, 1 } };
   put_textured_triangle(&s, coords);

   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   decode(&builder, &decoder, &s);
   GX_CHECK(s_frame.draw_count == 1u);
   GX_CHECK((s_frame.flags & GX_FRAME_FLAG_TEXGEN_UNSUPPORTED) != 0u);
   uint32_t sets = 0;
   const float *set = gx_frame_vertex_texcoords(&s_frame, 0, &sets);
   GX_CHECK(sets == 1u && set[0] == 0.0f && set[2] == 1.0f);
}

/* Guest memory for TLUT tests: a palette at 0x9000, a C8 image at 0xA000. */
static uint8_t s_tlut_memory[0x2000];

static const uint8_t *
read_tlut_memory(void *user, uint32_t address, uint32_t size)
{
   (void) user;
   if (address < 0x9000u || address - 0x9000u > sizeof(s_tlut_memory) ||
       size > sizeof(s_tlut_memory) - (address - 0x9000u)) {
      return NULL;
   }
   return &s_tlut_memory[address - 0x9000u];
}

/* 5-bit channel to 8 bits, by bit replication. */
static uint8_t
expand5(unsigned v)
{
   return (uint8_t) ((v << 3) | (v >> 2));
}

static uint8_t s_tmem[GX_TMEM_TLUT_SIZE];

/* The gx_libogc_textured palette texture: a 16-entry opaque RGB555 ramp from
 * black to green, and an 8x4 C8 image whose texel i holds index i & 15. */
static void
fill_tlut_memory(void)
{
   memset(s_tlut_memory, 0, sizeof(s_tlut_memory));
   for (unsigned i = 0; i < 16; i++) {
      const unsigned entry = 0x8000u | ((i * 2u) << 5);
      s_tlut_memory[i * 2u] = (uint8_t) (entry >> 8);
      s_tlut_memory[i * 2u + 1u] = (uint8_t) entry;
   }
   for (unsigned i = 0; i < 32; i++) {
      s_tlut_memory[0x1000u + i] = (uint8_t) (i & 15u);
   }
}

static void
init_tlut_builder(gx_frame_builder *builder, gx_fifo_decoder *decoder)
{
   GX_CHECK(gx_fifo_decoder_init(decoder, NULL));
   GX_CHECK(gx_frame_builder_init(builder, decoder, &s_frame));
   gx_frame_builder_set_memory(builder, read_tlut_memory, NULL);
   gx_frame_builder_set_tmem(builder, s_tmem);
}

GX_TEST(frame_builder_copies_tlut_loads_and_decodes_c8)
{
   fill_tlut_memory();
   memset(s_tmem, 0xEE, sizeof(s_tmem));
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   init_tlut_builder(&builder, &decoder);

   /* libogc GX_LoadTlut to GX_TLUT0 (TMEM 0xC0000) with GX_TLUT_16: BP 0x64
    * is the source >> 5; BP 0x65 is (0xC0000 - 0x80000) >> 9 = 0x200 with
    * one 32-byte unit in bits 10-20. */
   gx_frame_builder_on_bp(&builder, 0x64, 0x9000u >> 5);
   gx_frame_builder_on_bp(&builder, 0x65, 0x200u | (1u << 10));
   GX_CHECK(builder.tlut_copies == 1u);
   GX_CHECK(builder.tlut_failures == 0u);
   GX_CHECK(s_tmem[0x40000u] == 0x80u && s_tmem[0x40003u] == 0x40u);
   GX_CHECK(s_tmem[0x40020u] == 0xEEu); /* only 32 bytes moved */

   /* The palette is a snapshot: rewriting guest memory changes nothing. */
   s_tlut_memory[2] = 0x00;

   /* GX_InitTexObjCI(8x4, GX_TF_CI8, GX_TLUT0) in map 0: TX_SETIMAGE0 8x4
    * format 9, TX_SETIMAGE3 address >> 5, TX_SETTLUT offset 0x200 in
    * RGB5A3 (2). */
   gx_frame_builder_on_bp(&builder, 0x88, 0x900C07u);
   gx_frame_builder_on_bp(&builder, 0x94, 0xA000u >> 5);
   gx_frame_builder_on_bp(&builder, 0x98, 0x200u | (2u << 10));
   gx_texture_map map;
   GX_CHECK(gx_bp_texture_map(&builder.bp, 0, &map));

   gx_tlut tlut;
   GX_CHECK(gx_frame_builder_tlut(&builder, &map, &tlut));
   GX_CHECK(tlut.entries == s_tmem + 0x40000u);
   GX_CHECK(tlut.format == GX_TLUT_RGB5A3);

   uint8_t rgba[8 * 4 * 4];
   GX_CHECK(gx_frame_builder_decode_texture(&builder, &map, rgba, sizeof(rgba)));
   for (unsigned y = 0; y < 4; y++) {
      for (unsigned x = 0; x < 8; x++) {
         const unsigned index = (y * 8u + x) & 15u;
         const uint8_t *t = &rgba[(y * 8u + x) * 4u];
         GX_CHECK(t[0] == 0u);
         GX_CHECK(t[1] == expand5(index * 2u));
         GX_CHECK(t[2] == 0u);
         GX_CHECK(t[3] == 255u);
      }
   }
   GX_CHECK(rgba[1 * 4 + 1] == 16u);   /* entry 1: G5 = 2 */
   GX_CHECK(rgba[15 * 4 + 1] == 247u); /* entry 15: G5 = 30 */
}

GX_TEST(frame_builder_rejects_tlut_loads_it_cannot_copy)
{
   fill_tlut_memory();
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   init_tlut_builder(&builder, &decoder);

   /* Source outside readable memory. */
   gx_frame_builder_on_bp(&builder, 0x64, 0x100000u >> 5);
   gx_frame_builder_on_bp(&builder, 0x65, 0x200u | (1u << 10));
   /* The last 512-byte unit with two 32-byte units would run past TMEM. */
   gx_frame_builder_on_bp(&builder, 0x64, 0x9000u >> 5);
   gx_frame_builder_on_bp(&builder, 0x65, 0x3FFu | (32u << 10));
   GX_CHECK(builder.tlut_copies == 0u);
   GX_CHECK(builder.tlut_failures == 2u);
   /* Exactly filling the last unit is fine. */
   gx_frame_builder_on_bp(&builder, 0x65, 0x3FFu | (16u << 10));
   GX_CHECK(builder.tlut_copies == 1u);

   /* Without TMEM, loads are counted as failures and palettes are missing. */
   gx_frame_builder_set_tmem(&builder, NULL);
   gx_frame_builder_on_bp(&builder, 0x65, 0x200u | (1u << 10));
   GX_CHECK(builder.tlut_failures == 3u);
   gx_frame_builder_on_bp(&builder, 0x88, 0x900C07u);
   gx_frame_builder_on_bp(&builder, 0x94, 0xA000u >> 5);
   gx_texture_map map;
   GX_CHECK(gx_bp_texture_map(&builder.bp, 0, &map));
   gx_tlut tlut;
   uint8_t rgba[8 * 4 * 4];
   GX_CHECK(!gx_frame_builder_tlut(&builder, &map, &tlut));
   GX_CHECK(!gx_frame_builder_decode_texture(&builder, &map, rgba, sizeof(rgba)));

   /* A non-indexed format needs no TMEM: 4x4 RGB565 of zero bytes is black. */
   gx_frame_builder_on_bp(&builder, 0x88, 0x400C03u);
   GX_CHECK(gx_bp_texture_map(&builder.bp, 0, &map));
   uint8_t black[4 * 4 * 4];
   GX_CHECK(gx_frame_builder_decode_texture(&builder, &map, black, sizeof(black)));
   GX_CHECK(black[0] == 0u && black[3] == 255u);
}

GX_TEST(frame_copy_copies_used_entries_only)
{
   static gx_frame copy;
   fill_round_trip_frame(&s_frame);
   s_frame.dropped_draws = 4;
   s_frame.copy_count = 1;
   memset(&s_frame.copies[0], 0, sizeof(s_frame.copies[0]));
   s_frame.copies[0].src_x = 40;
   s_frame.copies[0].draw_index = 2;
   memset(&copy, 0xA5, sizeof(copy));

   GX_CHECK(gx_frame_copy(&copy, &s_frame));
   GX_CHECK(copy.draw_count == 2u && copy.vertex_count == 4u && copy.state_count == 2u);
   GX_CHECK(copy.copy_count == 1u && copy.copies[0].src_x == 40u);
   GX_CHECK(copy.flags == GX_FRAME_FLAG_UNTRANSFORMED);
   GX_CHECK(copy.dropped_draws == 4u);
   GX_CHECK(memcmp(copy.draws, s_frame.draws, 2 * sizeof(copy.draws[0])) == 0);
   GX_CHECK(memcmp(copy.states, s_frame.states, 2 * sizeof(copy.states[0])) == 0);
   GX_CHECK(memcmp(copy.vertices, s_frame.vertices, 4 * sizeof(copy.vertices[0])) == 0);
   /* Entries past the counts are untouched. */
   GX_CHECK(copy.vertices[4].color[0] == 0xA5u);
   GX_CHECK(copy.draws[2].count == 0xA5A5A5A5u);

   s_frame.vertex_count = GX_FRAME_MAX_VERTICES + 1u;
   GX_CHECK(!gx_frame_copy(&copy, &s_frame));
   GX_CHECK(!gx_frame_copy(NULL, &s_frame));
}

GX_TEST(frame_builder_records_efb_copies_in_draw_order)
{
   static gx_frame frame;
   gx_fifo_decoder decoder;
   gx_frame_builder builder;

   GX_CHECK(gx_fifo_decoder_init(&decoder, NULL));
   GX_CHECK(gx_frame_builder_init(&builder, &decoder, &frame));
   frame.draw_count = 3;
   gx_frame_builder_on_bp(&builder, GX_BP_EFB_TOP_LEFT, 8u | (12u << 10));
   gx_frame_builder_on_bp(&builder, GX_BP_EFB_SIZE, 63u | (31u << 10));
   gx_frame_builder_on_bp(&builder, GX_BP_EFB_DEST, 0x1000u >> 5);
   gx_frame_builder_on_bp(&builder, GX_BP_COPY_EXECUTE, 1u << 14);

   GX_CHECK(frame.copy_count == 1u);
   GX_CHECK(frame.copies[0].draw_index == 3u);
   GX_CHECK(frame.copies[0].src_x == 8u && frame.copies[0].src_y == 12u);
   GX_CHECK(frame.copies[0].width == 64u && frame.copies[0].height == 32u);
   GX_CHECK(frame.copies[0].dest_address == 0x1000u && frame.copies[0].to_xfb);

   /* Copies a frame has no room for are counted, not recorded. */
   for (unsigned i = 1; i < GX_FRAME_MAX_COPIES + 2u; i++) {
      gx_frame_builder_on_bp(&builder, GX_BP_COPY_EXECUTE, (uint32_t) i);
   }
   GX_CHECK(frame.copy_count == GX_FRAME_MAX_COPIES);
   GX_CHECK(frame.dropped_copies == 2u);
}

/* One primitive of `count` vertices in VAT 0 (direct XYZ F32 position, RGBA8
 * colour 0), each at (x, 0, 0), as a stream of its own. */
static void
put_list_primitive(stream *s, uint8_t opcode, uint8_t count, float x)
{
   put_u8(s, opcode);
   put_u8(s, 0x00);
   put_u8(s, count);
   for (unsigned i = 0; i < count; i++) {
      put_float(s, x + (float) i);
      put_float(s, 0.0f);
      put_float(s, 0.0f);
      put_be32(s, 0xFFFFFFFFu);
   }
}

/* Decode one more stream through an initialised decoder and builder. */
static void
decode_more(gx_fifo_decoder *decoder, const stream *s)
{
   GX_CHECK(gx_fifo_decode(decoder, s->bytes, s->length) == GX_FIFO_OK);
}

static void
init_merge_builder(gx_frame_builder *builder, gx_fifo_decoder *decoder,
                   gx_fifo_callbacks *callbacks)
{
   memset(callbacks, 0, sizeof(*callbacks));
   callbacks->user = builder;
   callbacks->on_xf = gx_frame_builder_on_xf;
   callbacks->on_bp = gx_frame_builder_on_bp;
   callbacks->on_primitive = gx_frame_builder_on_primitive;
   GX_CHECK(gx_fifo_decoder_init(decoder, callbacks));
   GX_CHECK(gx_frame_builder_init(builder, decoder, &s_frame));
   stream setup = { .length = 0 };
   put_pos_color_format(&setup);
   decode_more(decoder, &setup);
}

GX_TEST(frame_builder_merges_list_draws_past_the_draw_limit)
{
   /* WiiStatic draws its picture as tens of thousands of one-quad
    * GX_Begin/GX_End pairs with the same state. Each must not take a draw
    * of its own, or everything after the first GX_FRAME_MAX_DRAWS is lost. */
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_fifo_callbacks callbacks;
   init_merge_builder(&builder, &decoder, &callbacks);

   const uint32_t quads = GX_FRAME_MAX_DRAWS * 4u;
   for (uint32_t i = 0; i < quads; i++) {
      stream s = { .length = 0 };
      put_list_primitive(&s, 0x80, 4, (float) i); /* quads, VAT 0 */
      decode_more(&decoder, &s);
   }

   GX_CHECK(s_frame.dropped_draws == 0u);
   GX_CHECK(s_frame.draw_count == 1u);
   GX_CHECK(s_frame.state_count == 1u);
   GX_CHECK(s_frame.vertex_count == quads * 4u);
   GX_CHECK(s_frame.draws[0].primitive == GX_PRIMITIVE_QUADS);
   GX_CHECK(s_frame.draws[0].first == 0u);
   GX_CHECK(s_frame.draws[0].count == quads * 4u);
   GX_CHECK(s_frame.vertices[4u * (quads - 1u)].position[0] == (float) (quads - 1u));
}

GX_TEST(frame_builder_takes_as_many_draws_as_its_limit)
{
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_fifo_callbacks callbacks;
   init_merge_builder(&builder, &decoder, &callbacks);
   GX_CHECK(builder.draw_limit == GX_FRAME_DEFAULT_DRAWS);

   stream strip = { .length = 0 };
   put_list_primitive(&strip, 0x98, 3, 0.0f); /* strips never merge */

   /* 0 is the default, and too much is what a frame has room for. */
   gx_frame_builder_set_draw_limit(&builder, 9);
   gx_frame_builder_set_draw_limit(&builder, 0);
   GX_CHECK(builder.draw_limit == GX_FRAME_DEFAULT_DRAWS);
   gx_frame_builder_set_draw_limit(&builder, GX_FRAME_MAX_DRAWS + 1u);
   GX_CHECK(builder.draw_limit == GX_FRAME_MAX_DRAWS);
   for (uint32_t i = 0; i < GX_FRAME_MAX_DRAWS + 2u; i++) {
      decode_more(&decoder, &strip);
   }
   GX_CHECK(s_frame.draw_count == GX_FRAME_MAX_DRAWS);
   GX_CHECK(s_frame.dropped_draws == 2u);
   GX_CHECK(s_frame.vertex_count == GX_FRAME_MAX_DRAWS * 3u);
   GX_CHECK(builder.peak_draws == GX_FRAME_MAX_DRAWS + 2u);

   /* A lower limit counts from the next frame; the peak stays. */
   gx_frame_clear(&s_frame);
   gx_frame_builder_set_draw_limit(&builder, 3);
   for (unsigned i = 0; i < 5; i++) {
      decode_more(&decoder, &strip);
   }
   GX_CHECK(s_frame.draw_count == 3u && s_frame.dropped_draws == 2u);
   GX_CHECK(builder.peak_draws == GX_FRAME_MAX_DRAWS + 2u);
}

GX_TEST(frame_builder_merges_only_independent_primitives_in_order)
{
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_fifo_callbacks callbacks;
   init_merge_builder(&builder, &decoder, &callbacks);

   stream s = { .length = 0 };
   put_list_primitive(&s, 0x90, 3, 0.0f);  /* triangles */
   put_list_primitive(&s, 0x90, 3, 0.0f);  /* triangles: merged */
   put_list_primitive(&s, 0x98, 3, 0.0f);  /* triangle strip: own draw */
   put_list_primitive(&s, 0x98, 3, 0.0f);  /* strips never merge */
   put_list_primitive(&s, 0xA8, 2, 0.0f);  /* lines */
   put_list_primitive(&s, 0xB8, 1, 0.0f);  /* points: other primitive */
   put_list_primitive(&s, 0xB8, 1, 0.0f);  /* points: merged */
   decode_more(&decoder, &s);

   GX_CHECK(s_frame.dropped_draws == 0u);
   GX_CHECK(s_frame.vertex_count == 16u);
   GX_CHECK(s_frame.draw_count == 5u);
   GX_CHECK(s_frame.draws[0].primitive == GX_PRIMITIVE_TRIANGLES);
   GX_CHECK(s_frame.draws[0].first == 0u && s_frame.draws[0].count == 6u);
   GX_CHECK(s_frame.draws[1].primitive == GX_PRIMITIVE_TRIANGLE_STRIP);
   GX_CHECK(s_frame.draws[1].first == 6u && s_frame.draws[1].count == 3u);
   GX_CHECK(s_frame.draws[2].first == 9u && s_frame.draws[2].count == 3u);
   GX_CHECK(s_frame.draws[3].primitive == GX_PRIMITIVE_LINES);
   GX_CHECK(s_frame.draws[3].count == 2u);
   GX_CHECK(s_frame.draws[4].primitive == GX_PRIMITIVE_POINTS);
   GX_CHECK(s_frame.draws[4].first == 14u && s_frame.draws[4].count == 2u);
}

GX_TEST(frame_builder_does_not_merge_across_state_or_efb_copy)
{
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_fifo_callbacks callbacks;
   init_merge_builder(&builder, &decoder, &callbacks);

   stream s = { .length = 0 };
   put_list_primitive(&s, 0x90, 3, 0.0f);
   put_bp(&s, 0x40, 0x000017u); /* Z mode changes: a new state */
   put_list_primitive(&s, 0x90, 3, 0.0f);
   decode_more(&decoder, &s);
   /* An EFB copy between two equal draws must stay between them. */
   gx_frame_builder_on_bp(&builder, GX_BP_EFB_SIZE, 63u | (31u << 10));
   gx_frame_builder_on_bp(&builder, GX_BP_COPY_EXECUTE, 1u << 14);
   s.length = 0;
   put_list_primitive(&s, 0x90, 3, 0.0f);
   decode_more(&decoder, &s);

   GX_CHECK(s_frame.dropped_draws == 0u);
   GX_CHECK(s_frame.draw_count == 3u);
   GX_CHECK(s_frame.state_count == 2u);
   GX_CHECK(s_frame.draws[0].state == 0u && s_frame.draws[1].state == 1u);
   GX_CHECK(s_frame.draws[2].state == 1u);
   GX_CHECK(s_frame.copy_count == 1u && s_frame.copies[0].draw_index == 2u);
}

GX_TEST(frame_builder_builds_a_state_only_after_a_register_changed)
{
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_fifo_callbacks callbacks;
   init_merge_builder(&builder, &decoder, &callbacks);

   stream s = { .length = 0 };
   for (unsigned i = 0; i < 20; i++) {
      s.length = 0;
      put_list_primitive(&s, 0x80, 4, (float) i);
      decode_more(&decoder, &s);
   }
   GX_CHECK(builder.states_built == 1u);

   /* A matrix moves vertices; it is no part of the state. */
   const uint8_t one[4] = { 0x3F, 0x80, 0x00, 0x00 };
   gx_frame_builder_on_xf(&builder, 0x0000, one, 1);
   s.length = 0;
   put_list_primitive(&s, 0x80, 4, 0.0f);
   decode_more(&decoder, &s);
   GX_CHECK(builder.states_built == 1u);
   GX_CHECK(s_frame.state_count == 1u && s_frame.draw_count == 1u);

   /* The number of texgens is, though it is an XF register. */
   const uint8_t texgens[4] = { 0, 0, 0, 1 };
   gx_frame_builder_on_xf(&builder, GX_XF_NUM_TEXGENS, texgens, 1);
   decode_more(&decoder, &s);
   GX_CHECK(builder.states_built == 2u);
   GX_CHECK(s_frame.state_count == 2u && s_frame.states[1].texcoords == 1u);

   gx_frame_builder_on_bp(&builder, 0x40, 0x000017u); /* Z mode */
   decode_more(&decoder, &s);
   GX_CHECK(builder.states_built == 3u);
   GX_CHECK(s_frame.state_count == 3u && s_frame.states[2].depth.test);
   gx_frame_builder_on_bp(&builder, 0x40, 0x000017u); /* the same again */
   decode_more(&decoder, &s);
   GX_CHECK(builder.states_built == 3u);

   /* One address holds a TEV colour and a constant in turn, each written as
    * a pair of registers. */
   gx_frame_builder_on_bp(&builder, GX_BP_TEV_REGISTER0, 0x000011u);
   gx_frame_builder_on_bp(&builder, GX_BP_TEV_REGISTER0 + 1u, 0x000022u);
   decode_more(&decoder, &s);
   GX_CHECK(builder.states_built == 4u);
   GX_CHECK(s_frame.state_count == 4u);

   /* An empty frame has no state to use again. */
   gx_frame_clear(&s_frame);
   decode_more(&decoder, &s);
   GX_CHECK(builder.states_built == 5u);
   GX_CHECK(s_frame.state_count == 1u && s_frame.states[0].depth.test);
}

/* VAT 0 with direct XYZ F32 position, RGBA8 colour 0 and ST F32 texcoord 0,
 * and `texgens` texgens that all pass TEX0 through. */
static void
put_textured_quad_format(stream *s, unsigned texgens)
{
   put_cp(s, 0x50, 0x00002200u); /* VCD_LO: POS, CLR0 direct */
   put_cp(s, 0x60, 0x00000001u); /* VCD_HI: TEX0 direct */
   put_cp(s, 0x70, 0x01216009u); /* VAT A: POS XYZ F32, CLR0 RGBA8, TEX0 ST F32 */
   const float identity[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
   put_xf(s, 60u * 4u, identity, 12);
   /* MATINDEX A and B: every texgen uses the identity at row 60. */
   put_xf_word(s, 0x1018, (60u << 6) | (60u << 12) | (60u << 18) | (60u << 24));
   put_xf_word(s, 0x1019, 60u | (60u << 6) | (60u << 12) | (60u << 18));
   put_xf_word(s, 0x103F, texgens);
   for (unsigned t = 0; t < texgens; t++) {
      put_xf_word(s, (uint16_t) (0x1040u + t), 5u << 7); /* ST from TEX0 */
   }
}

static void
put_textured_quad(stream *s, float x, float y)
{
   put_u8(s, 0x80); /* quads, VAT 0 */
   put_u8(s, 0x00);
   put_u8(s, 0x04);
   for (unsigned i = 0; i < 4; i++) {
      put_float(s, x + (float) (i & 1u));
      put_float(s, y + (float) (i >> 1));
      put_float(s, 0.0f);
      put_be32(s, 0x80808080u);
      put_float(s, (float) (i & 1u));
      put_float(s, (float) (i >> 1));
   }
}

/* Decode `quads` textured quads, a row of 320 at a time. */
static void
decode_textured_quads(gx_fifo_decoder *decoder, uint32_t quads)
{
   for (uint32_t q = 0; q < quads; q++) {
      stream s = { .length = 0 };
      put_textured_quad(&s, (float) (q % 320u) * 2.0f, (float) (q / 320u) * 2.0f);
      decode_more(decoder, &s);
   }
}

GX_TEST(frame_holds_a_full_screen_of_textured_quads)
{
   /* Wii Static: about 87,000 2x2-pixel quads a frame, one texgen each. */
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_fifo_callbacks callbacks;
   init_merge_builder(&builder, &decoder, &callbacks);
   stream setup = { .length = 0 };
   put_textured_quad_format(&setup, 1);
   decode_more(&decoder, &setup);

   const uint32_t quads = 87436u;
   decode_textured_quads(&decoder, quads);

   GX_CHECK(s_frame.dropped_draws == 0u);
   GX_CHECK(s_frame.draw_count == 1u);
   GX_CHECK(s_frame.vertex_count == quads * 4u);
   GX_CHECK(s_frame.texcoord_count == quads * 4u);
   uint32_t sets = 0;
   const float *set = gx_frame_vertex_texcoords(&s_frame, quads * 4u - 1u, &sets);
   GX_CHECK(sets == 1u && set[0] == 1.0f && set[1] == 1.0f && set[2] == 1.0f);
   /* The last quad is number 75 of its row. */
   GX_CHECK(s_frame.vertices[quads * 4u - 1u].position[0] == 75.0f * 2.0f + 1.0f);
}

GX_TEST(frame_drops_draws_past_the_texcoord_pool)
{
   /* Eight texgens a vertex fill the pool after an eighth of the vertices. */
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_fifo_callbacks callbacks;
   init_merge_builder(&builder, &decoder, &callbacks);
   stream setup = { .length = 0 };
   put_textured_quad_format(&setup, 8);
   decode_more(&decoder, &setup);

   const uint32_t fit = GX_FRAME_MAX_TEXCOORD_SETS / (8u * 4u);
   decode_textured_quads(&decoder, fit + 1u);

   GX_CHECK(s_frame.vertex_count == fit * 4u);
   GX_CHECK(s_frame.texcoord_count == GX_FRAME_MAX_TEXCOORD_SETS);
   GX_CHECK(s_frame.dropped_draws == 1u);
   GX_CHECK(builder.last_error == GX_VERTEX_SHORT);
   uint32_t sets = 0;
   const float *set = gx_frame_vertex_texcoords(&s_frame, fit * 4u - 1u, &sets);
   GX_CHECK(sets == 8u && set[21] == 1.0f && set[22] == 1.0f);
}

/* The place of a triangle's first corner in EFB pixels. */
static void
corner_pixel(float out[2])
{
   const float *p = s_frame.vertices[s_frame.draws[s_frame.draw_count - 1u].first].position;
   out[0] = (p[0] / p[3] + 1.0f) * 320.0f;
   out[1] = (1.0f - p[1] / p[3]) * 264.0f;
}

GX_TEST(frame_scissor_box_offset_and_sizes_reach_the_draw)
{
   static const float triangle[3][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 } };
   stream s = { .length = 0 };
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   float pixel[2];
   put_pos_color_format(&s);
   put_identity_matrix(&s, 0);
   put_ortho(&s, 1, -1, -1, 1, 0, 1);
   put_viewport(&s, 0, 0, 640, 528);
   put_triangle(&s, triangle);
   decode(&builder, &decoder, &s);

   s.length = 0;
   put_triangle(&s, triangle);
   gx_frame_builder_on_bp(&builder, 0x20, (342u + 100u) << 12 | (342u + 50u));
   gx_frame_builder_on_bp(&builder, 0x21, (342u + 299u) << 12 | (342u + 169u));
   gx_frame_builder_on_bp(&builder, 0x59, (342u + 20u) / 2u << 10 | (342u + 40u) / 2u);
   gx_frame_builder_on_bp(&builder, 0x22, 30u << 8 | 12u);
   decode_more(&decoder, &s);

   /* Two states, so the draws are not joined. */
   GX_CHECK(s_frame.draw_count == 2u && s_frame.state_count == 2u);
   GX_CHECK(s_frame.states[0].scissor.width == 640u && s_frame.states[0].sizes.line == 6u);
   const gx_draw_state *state = &s_frame.states[1];
   GX_CHECK(state->scissor.x == 60u && state->scissor.y == 30u);
   GX_CHECK(state->scissor.width == 200u && state->scissor.height == 120u);
   GX_CHECK(state->sizes.line == 12u && state->sizes.point == 30u);
   /* The middle of the screen, moved 40 left and 20 up like the box. */
   corner_pixel(pixel);
   GX_CHECK(fabsf(pixel[0] - 280.0f) < 0.01f && fabsf(pixel[1] - 244.0f) < 0.01f);
}
