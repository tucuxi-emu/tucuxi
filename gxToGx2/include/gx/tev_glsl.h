/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief TEV to GLSL: the pixel shader for a shader ID (ADR 0004).
 *
 * The generated shader gives the results of Dolphin's PixelShaderGen, which
 * match the hardware's 8-bit inputs and 11-bit signed registers. The numbers
 * are whole but held in floats, where all of them are exact: the Wii U's GPU
 * does one integer multiply, shift or conversion in the time of four or five
 * float operations. In integers the rules are:
 *
 * - inputs a, b and c are masked to 8 bits, d keeps 11 signed bits;
 * - a regular stage computes ((d + bias) << s) +/- ((((a << 8) +
 *   (b - a) * (c + (c >> 7))) << s) + 128 for add, 127 for subtract) >> 8,
 *   then >> 1 for the 1/2 scale (no rounding bias then), with s 0, 1 or 2;
 * - compare stages (bias 3) add c to d when a > b or a == b, over R8,
 *   GR16, BGR24 or per-component RGB8 (A8 for alpha), chosen by scale and op;
 * - results clamp to 0..255 or to -1024..1023;
 * - the last stage's result is output whatever its destination register;
 * - an output alpha of 1 becomes 0, then the alpha test runs.
 *
 * Texture and raster colours enter as whole numbers (round(255 * value)) after
 * their swap tables. Stages that do not sample read zero when no texture
 * coordinates are generated and 255 otherwise, as on hardware.
 *
 * Not covered: indirect texturing and the alpha bump raster channels
 * (they read zero).
 *
 * The shader's interface, which the renderer must match:
 *
 *     layout(std140, binding = GX_TEV_UNIFORM_BINDING) uniform TevState {
 *        vec4 tev_registers[4];    // PREV, C0, C1, C2 at the draw
 *        vec4 tev_konst[4];        // K0-K3
 *        vec4 tev_alpha_ref;       // x: ref0, y: ref1
 *     };
 *     layout(binding = slot) uniform sampler2D tex<slot>;  // gx_shader_texmap_slots()
 *     layout(location = 0) in vec4 color0;
 *     layout(location = 1) in vec4 color1;
 *     layout(location = 2 + n) in vec3 coord<n>;              // s, t, q
 *     layout(location = 0) out vec4 frag_color;
 *
 * gx_tev_uniforms is that block in C (std140: every member 16-byte vectors).
 * gx_tev_vertex_glsl() writes the matching pass-through vertex shader for
 * gxToGx2 frames, whose vertices are already in clip space.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gx/shader_id.h"

/** Generator version, stored with compiled shaders (gx_shader_store_info). */
#define GX_TEV_GLSL_VERSION 2u
/** Uniform block binding of TevState. */
#define GX_TEV_UNIFORM_BINDING 1u
/** Vertex attribute and varying locations. */
#define GX_TEV_LOCATION_COLOR0 0u
#define GX_TEV_LOCATION_COLOR1 1u
#define GX_TEV_LOCATION_COORD0 2u
#define GX_TEV_LOCATION_CLIP 10u /**< The clip-space position, for depth and fog. */

/** The TevState uniform block, std140. */
typedef struct gx_tev_uniforms
{
   float registers[GX_TEV_REGISTERS][4]; /**< PREV, C0, C1, C2 (RGBA, 11-bit signed). */
   float konst[GX_TEV_REGISTERS][4];     /**< K0-K3 (RGBA, 0-255). */
   float alpha_ref[4];                     /**< ref0, ref1, the fixed alpha, 0. */
   /* From here on only shaders with fog or a depth texture have the block. */
   int32_t fog_color[4];                   /**< RGB, and how far depth is shifted. */
   int32_t z_texture[4];                   /**< Weights of the texel's RGBA. */
   int32_t depth[4];                       /**< Depth texture bias, fog B, 0, 0. */
   float fog[4];                           /**< A, C, the centre's column, 0. */
   /** Range adjustment: how much the factor grows in each of ten steps of 32
    *  pixels from the centre, and two zeros. */
   float fog_range[3][4];
} gx_tev_uniforms;

/**
 * The uniform values for a draw: its TEV registers, konst colours and alpha
 * test references.
 */
void
gx_tev_uniforms_from_state(const gx_draw_state *state, gx_tev_uniforms *out);

/** Bytes of the uniform block gx_tev_uniforms_write() fills. */
#define GX_TEV_UNIFORM_BYTES (16u * 16u)

/**
 * Write the uniform block as the GPU reads it: 32-bit words in little-endian
 * order. The Wii U's CPU is big-endian and nothing swaps a uniform block on
 * the way to the shader (vertex buffers have an endian mode, blocks do not),
 * so a block copied from a struct gives the shader 0x7F000000 for 127.
 */
void
gx_tev_uniforms_write(const gx_tev_uniforms *uniforms, uint8_t out[GX_TEV_UNIFORM_BYTES]);

/**
 * Write the pixel shader for a shader ID, in GLSL 4.50.
 *
 * @param id        Shader ID (gx_shader_id_from_state()).
 * @param[out] out  Receives NUL-terminated GLSL.
 * @param size      Bytes available at `out`.
 * @param[out] length Optional: the GLSL's length without the NUL.
 *
 * @return false for an ID of another key version, an invalid stage count, or
 *         too small a buffer.
 */
bool
gx_tev_pixel_glsl(const gx_shader_id *id, char *out, size_t size, size_t *length);

/**
 * Write the pass-through vertex shader for frames with `texcoords` texture
 * coordinates per vertex: position (location 0, clip space), colour 0 and
 * the texture coordinates in, the pixel shader's varyings out. Colour 1 is
 * not carried by frames yet and reads as zero.
 *
 * Attribute locations: 0 position (vec4), 1 colour 0 (vec4), 2 + n
 * coordinate n (vec3).
 *
 * @return false for more than 8 coordinates or too small a buffer.
 */
bool
gx_tev_vertex_glsl(unsigned texcoords, char *out, size_t size, size_t *length);
