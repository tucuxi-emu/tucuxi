/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Vertices in arrays, of any number format, a batch at a time.
 *
 * Commercial programs keep positions, normals and coordinates in arrays that
 * the vertices index, mostly as 16-bit integers, and make several texture
 * coordinates out of a normal. gx/vertex_loop.h takes none of that. This path
 * takes one attribute of 16 vertices, then the next, so that what the draw's
 * vertices share is looked at once a batch and not once a vertex.
 *
 * It handles direct and indexed positions, one normal, one colour and
 * coordinates of every format, a position matrix for each vertex, and
 * every regular texture coordinate generator. Lit draws, a second colour,
 * tangents and texture matrices for each vertex are left to the general path,
 * whose results these are (tests compare the two).
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gx/cp_state.h"
#include "gx/lighting.h"
#include "gx/vertex.h"
#include "gx/xf_state.h"

/** Vectors a vertex can carry: position, normal and the coordinates. */
#define GX_BATCH_INPUTS (2u + GX_VERTEX_TEXCOORDS)

/** Where one attribute of a vertex is and how to read it. */
typedef struct gx_batch_attribute
{
   uint8_t input;           /**< Position 0, normal 1, coordinate n 2 + n. */
   uint8_t source;          /**< #gx_attr_source. */
   uint8_t format;          /**< #gx_component_format, or #gx_color_format. */
   uint8_t components;      /**< Numbers read, 1-3; the others are 0. */
   uint32_t offset;         /**< Of the value or the index in the vertex. */
   const uint8_t *entries;  /**< Host address of entry `first`. */
   uint32_t first;          /**< Lowest index the draw uses. */
   uint32_t stride;         /**< Bytes from entry to entry. */
   float scale;             /**< What an integer is multiplied by. */
} gx_batch_attribute;

/** One texture coordinate generator. */
typedef struct gx_batch_texgen
{
   uint8_t input;       /**< Vector it starts from, #GX_BATCH_INPUTS for zeros. */
   bool third;          /**< The vector's third number counts; else it is 1. */
   bool normalize;      /**< `m` gives a vector to normalize, then `post`. */
   uint8_t same_unit;   /**< Generator with the same normalized vector, or itself. */
   float m[3][4];
   float post[3][4];    /**< Only with `normalize`; else it is part of `m`. */
} gx_batch_texgen;

/** Everything about a draw that its vertices share. */
typedef struct gx_vertex_batch
{
   uint32_t size;           /**< Bytes of a vertex in the stream. */
   bool matrix_index;       /**< Its first byte is a position matrix index. */
   bool has_color;          /**< `color` is used. */
   uint8_t attributes;
   gx_batch_attribute attribute[GX_BATCH_INPUTS];
   gx_batch_attribute color;
   uint32_t vertex_mask;    /**< Colour bits the vertex gives, 0xRRGGBBAA. */
   uint32_t register_color; /**< The other bits, from the material register. */
   unsigned texgens;
   gx_batch_texgen texgen[GX_XF_TEXGENS];
} gx_vertex_batch;

/**
 * Describe a draw.
 *
 * @param[out] batch Receives the description.
 * @param format     The draw's vertex format.
 * @param cp         CP state, for the arrays.
 * @param xf         XF shadow.
 * @param lighting   From gx_lighting_from_xf() for @p xf.
 * @param bytes      The draw's vertices; their indices are read.
 * @param count      Number of vertices, at least 1.
 * @param read       Guest memory accessor, or NULL.
 * @param user       Passed to @p read.
 *
 * @return false if the draw needs the general path: something this one does
 *         not handle, or an array that is not all in memory.
 */
bool
gx_vertex_batch_prepare(gx_vertex_batch *batch,
                        const gx_vertex_format *format,
                        const gx_cp_state *cp,
                        const gx_xf_state *xf,
                        const gx_lighting *lighting,
                        const uint8_t *bytes,
                        uint32_t count,
                        gx_memory_read read,
                        void *user);

/**
 * Convert vertices.
 *
 * @param batch     From gx_vertex_batch_prepare() for the same vertices.
 * @param bytes     @p count vertices, at any alignment.
 * @param count     Number of vertices.
 * @param clip      Object space to clip space: one matrix, or with
 *                  `matrix_index` 64, of which those the draw names are read.
 * @param positions Receives a gx_frame_vertex for each vertex.
 * @param texcoords Receives s, t, q for each texgen of each vertex.
 */
void
gx_vertex_batch_run(const gx_vertex_batch *batch,
                    const uint8_t *bytes,
                    uint32_t count,
                    const float (*clip)[4][4],
                    void *positions,
                    float (*texcoords)[3]);
