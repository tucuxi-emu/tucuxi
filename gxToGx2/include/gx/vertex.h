/* SPDX-License-Identifier: GPL-2.0-or-later */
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
 * Directly supplied attributes are converted by gx_vertex_decode(). Indexed
 * attributes name an entry in a CP array in guest memory; this library never
 * touches guest memory itself, so gx_vertex_decode_indexed() takes a
 * #gx_memory_read callback that maps a guest span to host bytes. The entry at
 * `array_base + index * array_stride` is then decoded exactly like the direct
 * form (Dolphin `VertexLoader_Position`/`_Color`/`_TextCoord`/`_Normal`).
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
   GX_VERTEX_INVALID_ARGUMENT, /**< NULL state, bytes or output, or bad VAT. */
   GX_VERTEX_UNMAPPED       /**< An indexed entry lies outside readable memory. */
} gx_vertex_status;

/**
 * Map a span of guest memory to host bytes.
 *
 * @param user     Caller context passed through unchanged.
 * @param address  Guest address exactly as the CP array base holds it
 *                 (normally physical); the callback decides how to map it.
 * @param size     Number of bytes wanted.
 *
 * @return A host pointer to @p size readable big-endian bytes, or NULL if any
 *         part of the span is not memory. The bytes are only read, and only
 *         until the decode call returns.
 */
typedef const uint8_t *(*gx_memory_read)(void *user, uint32_t address, uint32_t size);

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

/**
 * How one VAT's vertices are laid out: only the attributes present, in
 * stream order. Working this out takes far longer than decoding a small
 * vertex, so it is kept until the registers it came from change.
 */
typedef struct gx_vertex_format {
   bool built;
   /* The registers it was built from. */
   uint32_t vcd_lo;
   uint32_t vcd_hi;
   gx_vat vat;
   uint32_t size;       /**< gx_cp_vertex_size(). */
   bool dequantize;     /**< 8-bit integers take the VAT's shift too. */
   uint8_t count;       /**< Entries in use below. */
   uint8_t attribute[GX_ATTR_COUNT];        /**< #gx_attr. */
   gx_attribute description[GX_ATTR_COUNT]; /**< Of each `attribute`. */
} gx_vertex_format;

/**
 * Make a format describe a VAT, building it only if it does not already.
 *
 * @param format Zeroed, or from an earlier call.
 * @param state  CP state.
 * @param vat    Vertex attribute table index (0-7).
 *
 * @return true if it had to be built. An invalid argument builds nothing.
 */
bool
gx_vertex_format_update(gx_vertex_format *format, const gx_cp_state *state, unsigned vat);

/**
 * gx_vertex_decode_indexed() with the format at hand, for many vertices.
 *
 * @param format From gx_vertex_format_update() for this @p state and @p vat.
 */
gx_vertex_status
gx_vertex_decode_format(const gx_vertex_format *format,
                        const gx_cp_state *state,
                        unsigned vat,
                        const uint8_t *bytes,
                        uint32_t length,
                        gx_memory_read read,
                        void *user,
                        gx_vertex *out);

/**
 * Decode one vertex whose attributes may be direct or indexed.
 *
 * Direct attributes behave as in gx_vertex_decode(). For an indexed attribute
 * the 8- or 16-bit big-endian index is read from @p bytes and the array entry
 * is fetched through @p read and decoded with the direct rules. Normals with
 * the VAT's "index 3" bit take three indices, one per vector, and vector n
 * is read `n * 3 * component size` bytes into its entry, as Dolphin does;
 * without the bit one index selects all of the vectors.
 *
 * @param state    CP state describing the vertex.
 * @param vat      Vertex attribute table the vertex was encoded with.
 * @param bytes    Raw vertex bytes.
 * @param length   Number of bytes available.
 * @param read     Guest memory accessor; with NULL, indexed attributes yield
 *                 #GX_VERTEX_INDEXED exactly like gx_vertex_decode().
 * @param user     Passed to @p read.
 * @param[out] out Receives the expanded vertex; always fully initialized.
 *
 * @return A #gx_vertex_status; #GX_VERTEX_UNMAPPED when @p read returns NULL.
 */
gx_vertex_status
gx_vertex_decode_indexed(const gx_cp_state *state,
                         unsigned vat,
                         const uint8_t *bytes,
                         uint32_t length,
                         gx_memory_read read,
                         void *user,
                         gx_vertex *out);
