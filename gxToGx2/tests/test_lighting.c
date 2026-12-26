/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Register words follow libogc's GX_SetChanCtrl() and GX_LoadLightObj():
 * material source in bit 0, lighting in bit 1, lights 0-3 in bits 2-5,
 * ambient source in bit 6, diffuse function in bits 7-8, attenuation in bits
 * 9-10 and lights 4-7 in bits 11-14. */
#include "test.h"

#include <math.h>
#include <string.h>

#include "gx/lighting.h"

#define MATERIAL_VERTEX 0x1u
#define LIT 0x2u
#define LIGHT0 0x4u
#define LIGHT1 0x8u
#define LIGHT7 0x4000u
#define AMBIENT_VERTEX 0x40u
#define DIFFUSE_SIGNED 0x80u
#define DIFFUSE_CLAMP 0x100u
#define SPECULAR 0x200u
#define SPOT 0x600u

static const uint8_t s_vertex[2][4] = { { 10, 20, 30, 40 }, { 50, 60, 70, 80 } };
static const float s_origin[3] = { 0, 0, 0 };
static const float s_up[3] = { 0, 0, 1 };

static void
load(gx_xf_state *state, uint32_t address, uint32_t word)
{
   const uint8_t bytes[4] = { (uint8_t) (word >> 24), (uint8_t) (word >> 16),
                              (uint8_t) (word >> 8), (uint8_t) word };
   gx_xf_load(state, (uint16_t) address, bytes, 1);
}

static void
load_float(gx_xf_state *state, uint32_t address, float value)
{
   uint32_t word;
   memcpy(&word, &value, sizeof(word));
   load(state, address, word);
}

/* One light as GX_LoadLightObj() sends it: 16 words from 0x600 + 16 n. */
static void
load_light(gx_xf_state *state, unsigned n, uint32_t color, const float values[12])
{
   const uint32_t base = 0x600u + 16u * n;
   load(state, base + 3u, color);
   for (unsigned i = 0; i < 12; i++) {
      load_float(state, base + 4u + i, values[i]);
   }
}

/* One channel with a white material and black ambient. */
static void
one_channel(gx_xf_state *state, uint32_t color, uint32_t alpha)
{
   gx_xf_reset(state);
   load(state, 0x1009, 1);
   load(state, 0x100C, 0xFFFFFFFFu);
   load(state, 0x100E, color);
   load(state, 0x1010, alpha);
}

static void
shade(const gx_xf_state *state, const float view[3], const float normal[3], uint8_t out[2][4])
{
   gx_lighting lighting;
   gx_lighting_from_xf(state, &lighting);
   gx_lighting_vertex(&lighting, view, normal, s_vertex, out);
}

static bool
is(const uint8_t c[4], unsigned r, unsigned g, unsigned b, unsigned a)
{
   return c[0] == r && c[1] == g && c[2] == b && c[3] == a;
}

GX_TEST(lighting_off_passes_the_material_on)
{
   gx_xf_state state;
   uint8_t out[2][4];
   gx_xf_reset(&state);
   load(&state, 0x1009, 2);
   load(&state, 0x100C, 0x11223344u);
   load(&state, 0x100D, 0x55667788u);
   /* Channel 0: register colour, vertex alpha. Channel 1 the other way. */
   load(&state, 0x100E, 0);
   load(&state, 0x1010, MATERIAL_VERTEX);
   load(&state, 0x100F, MATERIAL_VERTEX);
   load(&state, 0x1011, 0);
   shade(&state, s_origin, s_up, out);
   GX_CHECK(is(out[0], 0x11, 0x22, 0x33, 40));
   GX_CHECK(is(out[1], 50, 60, 70, 0x88));
}

GX_TEST(lighting_channels_not_in_use_are_zero)
{
   gx_xf_state state;
   uint8_t out[2][4];
   one_channel(&state, MATERIAL_VERTEX, MATERIAL_VERTEX);
   load(&state, 0x100F, MATERIAL_VERTEX);
   shade(&state, s_origin, s_up, out);
   GX_CHECK(is(out[0], 10, 20, 30, 40));
   GX_CHECK(is(out[1], 0, 0, 0, 0));
   load(&state, 0x1009, 0);
   shade(&state, s_origin, s_up, out);
   GX_CHECK(is(out[0], 0, 0, 0, 0));
}

GX_TEST(lighting_ambient_multiplies_the_material)
{
   gx_xf_state state;
   uint8_t out[2][4];
   one_channel(&state, LIT, LIT);
   load(&state, 0x100A, 0xFF804000u);
   load(&state, 0x100C, 0xC8C8C8FFu);
   shade(&state, s_origin, s_up, out);
   /* 200 * (l + (l >> 7)) >> 8 for l = 255, 128, 64; alpha ambient 0. */
   GX_CHECK(is(out[0], 200, 100, 50, 0));
   /* Ambient from the vertex. */
   load(&state, 0x100C, 0xFFFFFFFFu);
   load(&state, 0x100E, LIT | AMBIENT_VERTEX);
   shade(&state, s_origin, s_up, out);
   GX_CHECK(is(out[0], 255u * 10u >> 8, 255u * 20u >> 8, 255u * 30u >> 8, 0));
}

GX_TEST(lighting_diffuse_follows_the_angle)
{
   /* A light 60 degrees from the normal: cosine 0.5. */
   const float at[12] = { 1, 0, 0, 1, 0, 0, 86.602540f, 0, 50.0f, 0, 0, 0 };
   const float behind[12] = { 1, 0, 0, 1, 0, 0, 0, 0, -10.0f, 0, 0, 0 };
   gx_xf_state state;
   uint8_t out[2][4];
   one_channel(&state, LIT | LIGHT0 | DIFFUSE_CLAMP, 0);
   load_light(&state, 0, 0xC8640000u, at);
   shade(&state, s_origin, s_up, out);
   GX_CHECK(is(out[0], 255u * 100u >> 8, 255u * 50u >> 8, 0, 255));

   /* Behind the surface, clamp adds nothing and signed takes light away. */
   load(&state, 0x100A, 0xFFFFFFFFu);
   load_light(&state, 0, 0x64000000u, behind);
   shade(&state, s_origin, s_up, out);
   GX_CHECK(is(out[0], 255, 255, 255, 255));
   load(&state, 0x100E, LIT | LIGHT0 | DIFFUSE_SIGNED);
   shade(&state, s_origin, s_up, out);
   GX_CHECK(is(out[0], 255u * 156u >> 8, 255, 255, 255));

   /* Without a diffuse function the angle does not matter. */
   load(&state, 0x100A, 0);
   load(&state, 0x100E, LIT | LIGHT0);
   shade(&state, s_origin, s_up, out);
   GX_CHECK(is(out[0], 255u * 100u >> 8, 0, 0, 255));
}

GX_TEST(lighting_spot_falls_off_with_distance_and_angle)
{
   /* 10 away, straight ahead: 1 / (1 + 0.1 * 10) = 1/2. */
   const float near_light[12] = { 0, 1, 0, 1, 0.1f, 0, 0, 0, 10, 0, 0, 1 };
   /* Light pointing 60 degrees away: cosine 0.5, squared 1/4. */
   const float turned[12] = { 0, 0, 1, 1, 0, 0, 0, 0, 10, 0.8660254f, 0, 0.5f };
   gx_xf_state state;
   uint8_t out[2][4];
   one_channel(&state, LIT | LIGHT0 | DIFFUSE_CLAMP | SPOT, 0);
   load_light(&state, 0, 0xC8000000u, near_light);
   shade(&state, s_origin, s_up, out);
   GX_CHECK(out[0][0] == (255u * 100u >> 8));
   load_light(&state, 0, 0xC8000000u, turned);
   shade(&state, s_origin, s_up, out);
   GX_CHECK(out[0][0] == (255u * 50u >> 8));
   /* No distance terms at all: divided by zero, the light is at full. */
   const float zero[12] = { 1, 0, 0, 0, 0, 0, 0, 0, 10, 0, 0, 1 };
   load_light(&state, 0, 0xC8000000u, zero);
   shade(&state, s_origin, s_up, out);
   GX_CHECK(out[0][0] == ((255u * 201u) >> 8));
}

GX_TEST(lighting_specular_uses_the_half_angle)
{
   /* Half angle 60 degrees from the normal: 0.25 / (0.5 + 0.5 * 0.5). */
   const float light[12] = { 0, 0, 1, 0.5f, 0.5f, 0, 0, 0, 1000, 0.8660254f, 0, 0.5f };
   gx_xf_state state;
   uint8_t out[2][4];
   one_channel(&state, LIT | LIGHT0 | SPECULAR, 0);
   load_light(&state, 0, 0x96000000u, light);
   shade(&state, s_origin, s_up, out);
   GX_CHECK(out[0][0] == (255u * 50u >> 8));
   /* A surface facing away has no highlight: 0 / 0.5. */
   const float down[3] = { 0, 0, -1 };
   shade(&state, s_origin, down, out);
   GX_CHECK(out[0][0] == 0);
}

GX_TEST(lighting_adds_lights_and_stops_at_white)
{
   const float above[12] = { 1, 0, 0, 1, 0, 0, 0, 0, 5, 0, 0, 0 };
   gx_xf_state state;
   uint8_t out[2][4];
   /* Colour from lights 0 and 1, alpha from light 7 only. */
   one_channel(&state, LIT | LIGHT0 | LIGHT1, LIT | LIGHT7);
   load_light(&state, 0, 0x32C80000u, above);
   load_light(&state, 1, 0x32C80000u, above);
   load_light(&state, 7, 0xFFFFFF40u, above);
   shade(&state, s_origin, s_up, out);
   GX_CHECK(is(out[0], 255u * 100u >> 8, 255, 0, 255u * 64u >> 8));
}

GX_TEST(lighting_at_the_light_itself_uses_the_normal)
{
   const float here[12] = { 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0 };
   gx_xf_state state;
   uint8_t out[2][4];
   one_channel(&state, LIT | LIGHT0 | DIFFUSE_CLAMP, 0);
   load_light(&state, 0, 0x64000000u, here);
   shade(&state, s_origin, s_up, out);
   GX_CHECK(out[0][0] == (255u * 100u >> 8));
}

GX_TEST(lighting_knows_which_loads_change_it)
{
   GX_CHECK(gx_lighting_affected(0x600, 1));
   GX_CHECK(gx_lighting_affected(0x5FF, 2));
   GX_CHECK(gx_lighting_affected(0x67F, 1));
   GX_CHECK(!gx_lighting_affected(0x680, 1));
   GX_CHECK(!gx_lighting_affected(0x000, 12));
   GX_CHECK(!gx_lighting_affected(0x1008, 1));
   GX_CHECK(gx_lighting_affected(0x1008, 2));
   GX_CHECK(gx_lighting_affected(0x1011, 1));
   GX_CHECK(!gx_lighting_affected(0x1012, 1));
}

GX_TEST(xf_view_normal_uses_the_matrix_and_has_unit_length)
{
   /* Normal matrix for position matrix row 3: turn x into z, scaled by 2. */
   static const float matrix[9] = { 0, 0, 2, 0, 2, 0, -2, 0, 0 };
   gx_xf_state state;
   gx_xf_reset(&state);
   for (unsigned i = 0; i < 9; i++) {
      load_float(&state, 0x400u + 3u * 3u + i, matrix[i]);
   }
   const float x[3] = { 0.5f, 0, 0 };
   float out[3];
   gx_xf_view_normal(&state, 3, x, out);
   GX_CHECK(out[0] == 0.0f && out[1] == 0.0f && fabsf(out[2] + 1.0f) < 1e-6f);
   /* The index counts modulo 32, and the last ones run past the memory. */
   gx_xf_view_normal(&state, 35, x, out);
   GX_CHECK(fabsf(out[2] + 1.0f) < 1e-6f);
   gx_xf_view_normal(&state, 31, x, out);
   GX_CHECK(out[0] == 0.0f && out[1] == 0.0f && out[2] == 0.0f);
}
