/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief XF's colour channels and lights.
 */

#include "gx/lighting.h"

#include <math.h>
#include <string.h>

/* Words of one light in XF memory; the first three are unused. */
enum {
   LIGHT_WORDS = 16,
   LIGHT_COLOR = 3,
   LIGHT_COSINE = 4,
   LIGHT_DISTANCE = 7,
   LIGHT_POSITION = 10,
   LIGHT_DIRECTION = 13
};

bool
gx_lighting_affected(uint32_t address, unsigned count)
{
   const uint32_t end = address + count;
   return (address < GX_XF_LIGHT_BASE + GX_XF_LIGHT_WORDS && end > GX_XF_LIGHT_BASE) ||
          (address <= GX_XF_ALPHA_CONTROL0 + 1u && end > GX_XF_NUM_CHANNELS);
}

static uint32_t
xf_register(const gx_xf_state *state, uint32_t address)
{
   return state->registers[address - GX_XF_REGISTER_BASE];
}

/* Colours are 0xRRGGBBAA words. */
static void
unpack_color(uint32_t word, uint8_t out[4])
{
   out[0] = (uint8_t) (word >> 24);
   out[1] = (uint8_t) (word >> 16);
   out[2] = (uint8_t) (word >> 8);
   out[3] = (uint8_t) word;
}

static void
unpack_control(uint32_t word, gx_channel_control *out)
{
   out->vertex_material = (word & 1u) != 0;
   out->lit = (word & 2u) != 0;
   out->vertex_ambient = (word & 0x40u) != 0;
   out->diffuse = (uint8_t) ((word >> 7) & 3u);
   out->attenuation = (uint8_t) ((word >> 9) & 3u);
   /* Lights 0-3 in bits 2-5, lights 4-7 in bits 11-14. */
   out->lights = out->lit ? (uint8_t) (((word >> 2) & 0xFu) | ((word >> 7) & 0xF0u)) : 0u;
}

static void
unpack_light(const gx_xf_state *state, unsigned light, gx_light *out)
{
   const uint32_t *words = &state->lights[light * LIGHT_WORDS];
   unpack_color(words[LIGHT_COLOR], out->color);
   memcpy(out->cosine, &words[LIGHT_COSINE], sizeof(out->cosine));
   memcpy(out->distance, &words[LIGHT_DISTANCE], sizeof(out->distance));
   memcpy(out->position, &words[LIGHT_POSITION], sizeof(out->position));
   memcpy(out->direction, &words[LIGHT_DIRECTION], sizeof(out->direction));
}

void
gx_lighting_from_xf(const gx_xf_state *state, gx_lighting *out)
{
   memset(out, 0, sizeof(*out));
   if (!state) {
      return;
   }
   const uint32_t channels = xf_register(state, GX_XF_NUM_CHANNELS) & 3u;
   out->channels = (uint8_t) (channels > GX_CHANNELS ? GX_CHANNELS : channels);
   uint8_t used = 0;
   for (unsigned c = 0; c < out->channels; c++) {
      unpack_color(xf_register(state, GX_XF_AMBIENT0 + c), out->ambient[c]);
      unpack_color(xf_register(state, GX_XF_MATERIAL0 + c), out->material[c]);
      unpack_control(xf_register(state, GX_XF_COLOR_CONTROL0 + c), &out->color[c]);
      unpack_control(xf_register(state, GX_XF_ALPHA_CONTROL0 + c), &out->alpha[c]);
      used |= (uint8_t) (out->color[c].lights | out->alpha[c].lights);
   }
   for (unsigned light = 0; light < GX_LIGHTS; light++) {
      if (used & (1u << light)) {
         unpack_light(state, light, &out->lights[light]);
      }
   }
   out->needs_normal = used != 0;
}

static float
dot(const float a[3], const float b[3])
{
   return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static float
positive(float value)
{
   return value > 0.0f ? value : 0.0f;
}

static float
divide(float a, float b)
{
   if (b == 0.0f) {
      return a > 0.0f ? 1.0f : 0.0f;
   }
   return a / b;
}

/* a0 + a1 x + a2 x^2 */
static float
curve(const float a[3], float x)
{
   return a[0] + a[1] * x + a[2] * x * x;
}

/* How strongly a light shines on the vertex: its attenuation times the
 * diffuse term. */
static float
light_strength(const gx_light *light, const gx_channel_control *control,
               const float view[3], const float normal[3])
{
   float to_light[3];
   for (unsigned i = 0; i < 3; i++) {
      to_light[i] = light->position[i] - view[i];
   }
   const float square = dot(to_light, to_light);
   const float length = sqrtf(square);
   if (length > 0.0f) {
      for (unsigned i = 0; i < 3; i++) {
         to_light[i] /= length;
      }
   } else if (control->attenuation != GX_ATTENUATION_SPOT) {
      memcpy(to_light, normal, sizeof(to_light));
   }
   const float facing = dot(to_light, normal);

   float strength = 1.0f;
   if (control->attenuation == GX_ATTENUATION_SPOT) {
      const float cosine = positive(dot(to_light, light->direction));
      strength = divide(positive(curve(light->cosine, cosine)),
                        light->distance[0] + light->distance[1] * length +
                           light->distance[2] * square);
   } else if (control->attenuation == GX_ATTENUATION_SPECULAR) {
      const float cosine = facing >= 0.0f ? positive(dot(normal, light->direction)) : 0.0f;
      float falloff = curve(light->distance, cosine);
      if (control->diffuse != GX_DIFFUSE_NONE) {
         /* The hardware normalizes the distance terms here. */
         falloff = divide(falloff, sqrtf(dot(light->distance, light->distance)));
      }
      strength = divide(positive(curve(light->cosine, cosine)), falloff);
   }

   if (control->diffuse == GX_DIFFUSE_CLAMP) {
      strength *= positive(facing);
   } else if (control->diffuse != GX_DIFFUSE_NONE) {
      strength *= facing;
   }
   return strength;
}

/* A light's share of one component, rounded. The limit keeps the sum of
 * eight in range and gives a NaN a value. */
static int32_t
contribution(float strength, uint8_t color)
{
   const float value = strength * (float) color;
   if (value >= 65536.0f) {
      return 65536;
   }
   if (!(value > -65536.0f)) {
      return value <= -65536.0f ? -65536 : 0;
   }
   return (int32_t) lrintf(value);
}

static uint8_t
modulate(uint8_t material, int32_t light)
{
   const uint32_t level = light < 0 ? 0u : light > 255 ? 255u : (uint32_t) light;
   return (uint8_t) ((material * (level + (level >> 7))) >> 8);
}

/* Components `first` to `last` of a channel under one control register. */
static void
shade(const gx_lighting *lighting, const gx_channel_control *control, unsigned channel,
      unsigned first, unsigned last, const float view[3], const float normal[3],
      const uint8_t vertex[4], uint8_t out[4])
{
   const uint8_t *material =
      control->vertex_material ? vertex : lighting->material[channel];
   if (!control->lit) {
      for (unsigned i = first; i <= last; i++) {
         out[i] = material[i];
      }
      return;
   }
   const uint8_t *ambient = control->vertex_ambient ? vertex : lighting->ambient[channel];
   int32_t sum[4] = { ambient[0], ambient[1], ambient[2], ambient[3] };
   for (unsigned n = 0; n < GX_LIGHTS; n++) {
      if (control->lights & (1u << n)) {
         const gx_light *light = &lighting->lights[n];
         const float strength = light_strength(light, control, view, normal);
         for (unsigned i = first; i <= last; i++) {
            sum[i] += contribution(strength, light->color[i]);
         }
      }
   }
   for (unsigned i = first; i <= last; i++) {
      out[i] = modulate(material[i], sum[i]);
   }
}

void
gx_lighting_vertex(const gx_lighting *lighting, const float view[3], const float normal[3],
                   const uint8_t vertex[GX_CHANNELS][4], uint8_t out[GX_CHANNELS][4])
{
   memset(out, 0, GX_CHANNELS * 4u);
   for (unsigned c = 0; c < lighting->channels; c++) {
      shade(lighting, &lighting->color[c], c, 0, 2, view, normal, vertex[c], out[c]);
      shade(lighting, &lighting->alpha[c], c, 3, 3, view, normal, vertex[c], out[c]);
   }
}

bool
gx_lighting_unlit(const gx_lighting *lighting, uint32_t *vertex_mask, uint32_t *register_color)
{
   *vertex_mask = 0;
   *register_color = 0;
   if (lighting->channels == 0) {
      return true;
   }
   if (lighting->channels > 1u || lighting->color[0].lit || lighting->alpha[0].lit) {
      return false;
   }
   *vertex_mask = (lighting->color[0].vertex_material ? 0xFFFFFF00u : 0u) |
                  (lighting->alpha[0].vertex_material ? 0x000000FFu : 0u);
   const uint8_t *material = lighting->material[0];
   *register_color = (((uint32_t) material[0] << 24) | ((uint32_t) material[1] << 16) |
                      ((uint32_t) material[2] << 8) | material[3]) &
                     ~*vertex_mask;
   return true;
}
