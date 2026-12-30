/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief XF's two colour channels: material, ambient and up to eight lights.
 *
 * XF turns a vertex into two RGBA colours, the ones the TEV stages read as
 * the rasterized colour. Each channel has a material (a register or the
 * vertex's own colour). With lighting on, the material is multiplied by the
 * ambient plus the lights that shine on the vertex. Red, green and blue
 * have one control register and alpha another, so the two can differ.
 *
 * The arithmetic follows Dolphin's `VideoCommon/LightingShaderGen.cpp`, with
 * the division by zero its software renderer (`TransformUnit.cpp`) defines.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gx/xf_state.h"

/** Colour channels XF computes. */
#define GX_CHANNELS 2u
/** Lights XF holds. */
#define GX_LIGHTS 8u

/** How the angle between the normal and the light changes its strength. */
typedef enum gx_diffuse {
   GX_DIFFUSE_NONE = 0,  /**< GX_DF_NONE: it does not. */
   GX_DIFFUSE_SIGN = 1,  /**< GX_DF_SIGNED: the cosine, negative behind. */
   GX_DIFFUSE_CLAMP = 2  /**< GX_DF_CLAMP: the cosine, or 0 behind. */
} gx_diffuse;

/** How distance and direction change a light's strength. */
typedef enum gx_attenuation {
   GX_ATTENUATION_NONE = 0,     /**< GX_AF_NONE. */
   GX_ATTENUATION_SPECULAR = 1, /**< GX_AF_SPEC: a highlight. */
   GX_ATTENUATION_DIRECTION = 2, /**< No attenuation either. */
   GX_ATTENUATION_SPOT = 3      /**< GX_AF_SPOT: falloff and spot angle. */
} gx_attenuation;

/** One LitChannel register, decoded. */
typedef struct gx_channel_control
{
   bool vertex_material; /**< Material from the vertex, not the register. */
   bool vertex_ambient;  /**< Ambient from the vertex, not the register. */
   bool lit;             /**< Lighting on; off passes the material on. */
   uint8_t lights;       /**< Bit n: light n shines on this channel. */
   uint8_t diffuse;      /**< #gx_diffuse. */
   uint8_t attenuation;  /**< #gx_attenuation. */
} gx_channel_control;

/** One light, in view space. */
typedef struct gx_light
{
   uint8_t color[4];   /**< RGBA. */
   float cosine[3];    /**< Angle attenuation: a0 + a1 c + a2 c^2. */
   float distance[3];  /**< Distance attenuation: k0 + k1 d + k2 d^2. */
   float position[3];
   float direction[3]; /**< Also the half angle of a specular light. */
} gx_light;

/** Everything the colour channels depend on besides the vertex. */
typedef struct gx_lighting
{
   uint8_t channels;       /**< Channels in use, 0-2; the others are zero. */
   bool needs_normal;      /**< A light needs the vertex's view-space position
                            *   and normal. */
   uint8_t ambient[GX_CHANNELS][4];  /**< RGBA. */
   uint8_t material[GX_CHANNELS][4]; /**< RGBA. */
   gx_channel_control color[GX_CHANNELS]; /**< For red, green and blue. */
   gx_channel_control alpha[GX_CHANNELS]; /**< For alpha. */
   gx_light lights[GX_LIGHTS];
} gx_lighting;

/** Whether an XF load of `count` words at `address` changes the lighting. */
bool
gx_lighting_affected(uint32_t address, unsigned count);

/** Decode the channel registers and the lights. Lights no channel uses are
 *  zero. A NULL state gives no channels. */
void
gx_lighting_from_xf(const gx_xf_state *state, gx_lighting *out);

/**
 * Whether the colours need no light: channel 0 passes on a register or the
 * vertex's colour, and channel 1 is not in use.
 *
 * @param[out] vertex_mask    Bits the vertex's colour gives, 0xRRGGBBAA.
 * @param[out] register_color The other bits.
 */
bool
gx_lighting_unlit(const gx_lighting *lighting, uint32_t *vertex_mask, uint32_t *register_color);

/**
 * The colours of one vertex.
 *
 * @param lighting From gx_lighting_from_xf().
 * @param view     View-space position; only read when `needs_normal`.
 * @param normal   View-space unit normal; only read when `needs_normal`.
 * @param vertex   The vertex's colours, RGBA (white for one it lacks).
 * @param[out] out The two channels, RGBA.
 */
void
gx_lighting_vertex(const gx_lighting *lighting,
                   const float view[3],
                   const float normal[3],
                   const uint8_t vertex[GX_CHANNELS][4],
                   uint8_t out[GX_CHANNELS][4]);
