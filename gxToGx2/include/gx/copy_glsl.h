/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief The shader that turns a part of the EFB into a texture.
 *
 * GX converts while it copies: it picks channels, makes greyscale (Y) or YUV
 * of the colour, takes bytes out of the depth, drops low bits and halves the
 * size. One pixel shader does all of it, driven by a uniform block, so there
 * is nothing to compile when a program makes a new kind of copy.
 *
 * What ends up in which channel follows Dolphin's
 * Source/Core/VideoCommon/TextureConverterShaderGen.cpp (GPL-2.0-or-later).
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gx/bp_state.h"

/** Uniform block binding of CopyState. */
#define GX_COPY_UNIFORM_BINDING 1u

/** The CopyState uniform block, std140. Colours count from 0 to 255. */
typedef struct gx_copy_uniforms
{
   float rows[4][4];  /**< Weights of the source's RGBA, for each output channel. */
   float offset[4];   /**< Added to each output channel. */
   float drop[4];     /**< Size of a step: 1 for 8 bits, 16 for 4. */
   float top[4];      /**< The highest step, which becomes 1.0. */
   float source[4];   /**< Left, top, width and height in the EFB, 0-1. */
   float taps[4];     /**< Offset x and y of the four samples; 1 for depth; 0. */
} gx_copy_uniforms;

/** Bytes of the uniform block gx_copy_uniforms_write() fills. */
#define GX_COPY_UNIFORM_BYTES (9u * 16u)

/** The uniform values for a copy that gx_efb_copy_supported() accepts. */
void
gx_copy_uniforms_from_copy(const gx_efb_copy *copy, gx_copy_uniforms *out);

/** Write the block as the GPU reads it, little-endian (gx_tev_uniforms_write()). */
void
gx_copy_uniforms_write(const gx_copy_uniforms *uniforms, uint8_t out[GX_COPY_UNIFORM_BYTES]);

/**
 * Write the pixel shader, in GLSL 4.50. It goes with the vertex shader for
 * one texture coordinate (gx_tev_vertex_glsl()), which runs from 0 to 1 over
 * the texture made, and samples `efb`: the colour or the depth buffer.
 *
 * @return false for too small a buffer.
 */
bool
gx_copy_pixel_glsl(char *out, size_t size, size_t *length);
