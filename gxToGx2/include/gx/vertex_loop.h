/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief A short path from vertex bytes to frame vertices.
 *
 * Decoding a vertex into a gx_vertex and then transforming, lighting and
 * texturing it handles every format, one attribute at a time. Most programs
 * use few of them: float positions and texture coordinates and RGBA8 colours,
 * all in the stream, unlit. For those everything but the numbers is worked
 * out once per draw, and the vertices go through one loop.
 *
 * The results are the general path's (tests compare the two); a draw that
 * does not fit is left to it.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gx/lighting.h"
#include "gx/vertex.h"
#include "gx/xf_state.h"

/** Everything about a draw that its vertices share. */
typedef struct gx_vertex_loop
{
   uint32_t words;          /**< Vertex size in 32-bit words. */
   bool has_z;              /**< The position has a z; else it is 0. */
   uint32_t position;       /**< First word of the position. */
   uint32_t color;          /**< Word of the vertex colour. */
   uint32_t vertex_mask;    /**< Colour bits the vertex gives, 0xRRGGBBAA. */
   uint32_t register_color; /**< The other bits, from the material register. */
   float clip[4][4];        /**< Object space to clip space, by rows. */
   unsigned texgens;
   struct
   {
      uint32_t word;        /**< First word of the source coordinate. */
      bool identity;        /**< The coordinate is the source. */
      float m[3][3];        /**< (s, t, 1) to (s, t, q), by rows. */
   } texgen[GX_XF_TEXGENS];
} gx_vertex_loop;

/**
 * Describe a draw's loop.
 *
 * @param[out] loop Receives the description.
 * @param format    The draw's vertex format.
 * @param xf        XF shadow.
 * @param lighting  From gx_lighting_from_xf() for @p xf.
 * @param clip      gx_xf_clip_matrix() for the draw's position matrix.
 *
 * @return false if the draw needs the general path.
 */
bool
gx_vertex_loop_prepare(gx_vertex_loop *loop,
                       const gx_vertex_format *format,
                       const gx_xf_state *xf,
                       const gx_lighting *lighting,
                       const float clip[4][4]);

/**
 * Convert vertices.
 *
 * @param loop      From gx_vertex_loop_prepare().
 * @param bytes     @p count vertices, at any alignment.
 * @param count     Number of vertices.
 * @param positions Receives x, y, z, w and both RGBA8 colours, 24 bytes for
 *                  each vertex (a gx_frame_vertex).
 * @param texcoords Receives s, t, q for each texgen of each vertex.
 */
void
gx_vertex_loop_run(const gx_vertex_loop *loop,
                   const uint8_t *bytes,
                   uint32_t count,
                   void *positions,
                   float (*texcoords)[3]);
