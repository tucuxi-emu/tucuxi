/**
 * @file
 * @brief Conversion of raw GX vertex bytes into normalized float attributes.
 *
 * A primitive command carries raw vertex bytes laid out by the CP state:
 * matrix index bytes, position, normal, colors and texture coordinates, in
 * that order. This module decodes one vertex into floats the way GX's
 * fixed-function units interpret them, which is the input a GX2 vertex
 * stream must reproduce.
 *
 * Only directly supplied attributes are converted here. Indexed attributes
 * name an entry in a guest array and need that array's contents, so callers
 * resolve them with gx_cp_array_base(), gx_cp_array_stride() and the array
 * entry sizes in this header before decoding the entry as a direct value.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gx/cp_state.h"

/** Number of texture coordinate sets in a vertex. */
#define GX_VERTEX_TEXCOORDS 8

/** Number of matrix index bytes in a vertex (position plus 8 texture). */
#define GX_VERTEX_MATRIX_INDEXES 9

/** A vertex with every attribute expanded to float. */
typedef struct gx_vertex
{
   float position[3]; /**< x, y, z; z is 0 for two-component positions. */
   /** Normal, tangent and binormal; only the normal when the VAT has one. */
   float normals[GX_ATTR_MAX_COMPONENTS][3];
   float colors[2][4]; /**< RGBA in 0..1; alpha is 1 for RGB-only colors. */
   float texcoords[GX_VERTEX_TEXCOORDS][2]; /**< s, t; t is 0 for one component. */
   /** Position and texture matrix indices; an absent index reads as 0. */
   uint8_t matrix_index[GX_VERTEX_MATRIX_INDEXES];
   /** True for each present attribute, indexed by #gx_attr. */
   bool present[GX_ATTR_COUNT];
} gx_vertex;

/** Result of decoding one vertex. */
typedef enum gx_vertex_status {
   GX_VERTEX_OK = 0,        /**< The vertex was decoded. */
   GX_VERTEX_SHORT,         /**< Fewer bytes than the vertex format needs. */
   GX_VERTEX_INDEXED,       /**< The vertex uses indexed attributes; see file. */
   GX_VERTEX_BAD_FORMAT,    /**< An attribute uses an undefined color encoding. */
   GX_VERTEX_INVALID_ARGUMENT /**< NULL state, bytes or output, or bad VAT. */
} gx_vertex_status;

/**
 * Bytes occupied by one entry of an indexed attribute's array.
 *
 * The entry has the same layout as the direct form, except that a normal with
 * three indices is one entry per index and each entry holds one vector.
 *
 * @param state     CP state.
 * @param vat       Vertex attribute table the attribute refers to.
 * @param attribute Indexed attribute.
 *
 * @return Entry size in bytes, or 0 if the attribute is not indexable.
 */
uint32_t
gx_vertex_array_entry_size(const gx_cp_state *state, unsigned vat, gx_attr attribute);

/**
 * Decode one directly supplied vertex.
 *
 * Bytes are big-endian, in the hardware order. Integer components are scaled
 * by the VAT's fixed-point shift; unsigned bytes and shorts are left unscaled
 * unless the VAT's byte-dequantize bit is set, as on hardware.
 *
 * @param state    CP state describing the vertex.
 * @param vat      Vertex attribute table the vertex was encoded with.
 * @param bytes    Raw vertex bytes.
 * @param length   Number of bytes available.
 * @param[out] out Receives the expanded vertex; always fully initialized.
 *
 * @return A #gx_vertex_status.
 */
gx_vertex_status
gx_vertex_decode(const gx_cp_state *state,
                 unsigned vat,
                 const uint8_t *bytes,
                 uint32_t length,
                 gx_vertex *out);
