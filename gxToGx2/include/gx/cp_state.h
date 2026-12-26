/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Shadow of the GX command processor (CP) state that drives vertex fetch.
 *
 * The CP owns the vertex descriptors (VCD), the eight vertex attribute tables
 * (VAT A/B/C) and the array base/stride registers. Every primitive command in
 * the GX FIFO is sized and interpreted from this state, so a decoder must
 * track it before it can walk a command stream.
 *
 * Register layouts follow Dolphin's `CPMemory.h`, which matches YAGCD.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/** Number of vertex attribute tables (VAT 0 through 7). */
#define GX_VAT_COUNT 8

/** Number of CP arrays (position, normal, colors, texture coordinates, XF). */
#define GX_CP_ARRAY_COUNT 16

/** Largest number of components any GX attribute can carry. */
#define GX_ATTR_MAX_COMPONENTS 3

/** How a vertex attribute is supplied in a vertex. */
typedef enum gx_attr_source {
   GX_ATTR_NONE = 0,   /**< Attribute absent from the vertex. */
   GX_ATTR_DIRECT = 1, /**< Attribute value stored inline in the vertex. */
   GX_ATTR_INDEX8 = 2, /**< 8-bit index into the attribute's array. */
   GX_ATTR_INDEX16 = 3 /**< 16-bit index into the attribute's array. */
} gx_attr_source;

/** Numeric encoding of a direct vertex component. */
typedef enum gx_component_format {
   GX_COMPONENT_U8 = 0,
   GX_COMPONENT_S8 = 1,
   GX_COMPONENT_U16 = 2,
   GX_COMPONENT_S16 = 3,
   GX_COMPONENT_F32 = 4,
   GX_COMPONENT_RESERVED5 = 5, /**< Seen in retail software; treated as float. */
   GX_COMPONENT_RESERVED6 = 6, /**< Encodings 5-7 decode as float, per Dolphin. */
   GX_COMPONENT_RESERVED7 = 7
} gx_component_format;

/** Color encodings; the numeric size differs from the component format. */
typedef enum gx_color_format {
   GX_COLOR_RGB565 = 0,   /**< 2 bytes. */
   GX_COLOR_RGB888 = 1,   /**< 3 bytes. */
   GX_COLOR_RGB888X = 2,  /**< 4 bytes, pad byte ignored. */
   GX_COLOR_RGBA4444 = 3, /**< 2 bytes. */
   GX_COLOR_RGBA6666 = 4, /**< 3 bytes. */
   GX_COLOR_RGBA8888 = 5, /**< 4 bytes. */
   GX_COLOR_RESERVED6 = 6, /**< Undefined on hardware; rejected when sizing. */
   GX_COLOR_RESERVED7 = 7  /**< Undefined on hardware; rejected when sizing. */
} gx_color_format;

/**
 * Vertex attributes addressable through the CP state.
 *
 * Matrix index attributes are single bytes. Their order here matches the order
 * they occupy in a vertex, which is the order the decoder must read them.
 */
typedef enum gx_attr {
   GX_ATTR_POSMTXIDX = 0,
   GX_ATTR_TEX0MTXIDX,
   GX_ATTR_TEX1MTXIDX,
   GX_ATTR_TEX2MTXIDX,
   GX_ATTR_TEX3MTXIDX,
   GX_ATTR_TEX4MTXIDX,
   GX_ATTR_TEX5MTXIDX,
   GX_ATTR_TEX6MTXIDX,
   GX_ATTR_TEX7MTXIDX,
   GX_ATTR_POS,
   GX_ATTR_NRM,
   GX_ATTR_CLR0,
   GX_ATTR_CLR1,
   GX_ATTR_TEX0,
   GX_ATTR_TEX1,
   GX_ATTR_TEX2,
   GX_ATTR_TEX3,
   GX_ATTR_TEX4,
   GX_ATTR_TEX5,
   GX_ATTR_TEX6,
   GX_ATTR_TEX7,
   GX_ATTR_COUNT
} gx_attr;

/** Vertex attribute tables, one per VAT. */
typedef struct gx_vat {
   uint32_t group0; /**< Raw VAT A register (position, normal, colors, texcoord 0). */
   uint32_t group1; /**< Raw VAT B register (texcoords 1-4). */
   uint32_t group2; /**< Raw VAT C register (texcoords 4-7). */
} gx_vat;

/** Shadow of the command processor state. */
typedef struct gx_cp_state {
   uint32_t matrix_index_a; /**< MATINDEX_A: position/normal matrix indices. */
   uint32_t matrix_index_b; /**< MATINDEX_B: texture matrix indices. */
   uint32_t vcd_lo;         /**< VCD_LO: matrix index, pos, normal, color sources. */
   uint32_t vcd_hi;         /**< VCD_HI: texture coordinate sources. */
   gx_vat vat[GX_VAT_COUNT]; /**< Attribute tables for each vertex format. */
   uint32_t array_base[GX_CP_ARRAY_COUNT];  /**< Guest address of each array. */
   uint32_t array_stride[GX_CP_ARRAY_COUNT]; /**< Bytes between array entries. */
} gx_cp_state;

/**
 * Normalized description of one vertex attribute for one VAT.
 */
typedef struct gx_attribute {
   uint8_t components;        /**< Numbers in a position, texcoord or colour; vectors
                               *   in a normal (1, or 3 with tangent and binormal). */
   uint8_t component_format;  /**< #gx_component_format, or color format. */
   uint8_t color_format;       /**< #gx_color_format for colors, else 0. */
   uint8_t source;            /**< #gx_attr_source; GX_ATTR_NONE when absent. */
   uint8_t fraction;          /**< Fixed-point shift (0 when unused). */
} gx_attribute;

/**
 * Reset the CP state to its power-on default (all zero).
 *
 * @param state  CP state to reset.
 */
void
gx_cp_reset(gx_cp_state *state);

/**
 * Apply one CP register load from a `0x08` FIFO command.
 *
 * Unknown sub-commands are stored nowhere but still return true, since
 * hardware ignores them; callers that care can inspect the raw value first.
 * Register indexes beyond the valid range wrap, matching the CP.
 *
 * @param state    CP state to update.
 * @param command  Sub-command byte: register id in bits 7-4, index in bits 3-0.
 * @param value    Big-endian value word from the command.
 *
 * @return true if the command was applied, false if @p state is NULL.
 */
bool
gx_cp_load(gx_cp_state *state, uint8_t command, uint32_t value);

/**
 * Query one attribute of one VAT.
 *
 * @param state       CP state.
 * @param vat         Vertex attribute table index (0-7).
 * @param attribute   Attribute to describe.
 * @param[out] out    Receives the normalized attribute description.
 *
 * @return true if the attribute is present in vertices, false if absent or
 *         the arguments are invalid.
 */
bool
gx_cp_attribute(const gx_cp_state *state,
                unsigned vat,
                gx_attr attribute,
                gx_attribute *out);

/**
 * Compute the size in bytes of one vertex built from a VAT and the descriptors.
 *
 * A vertex of zero bytes is never legal, so 0 also signals an unusable VAT
 * (bad VAT index, undefined color format or missing position).
 *
 * @param state  CP state.
 * @param vat    Vertex attribute table index (0-7).
 *
 * @return Vertex size in bytes, or 0 on error.
 */
uint32_t
gx_cp_vertex_size(const gx_cp_state *state, unsigned vat);

/**
 * Look up the array base for an attribute.
 *
 * @param state     CP state.
 * @param attribute Attribute whose array base is wanted.
 *
 * @return Guest address of the array, or 0 for an invalid argument.
 */
uint32_t
gx_cp_array_base(const gx_cp_state *state, gx_attr attribute);

/**
 * Look up the array stride for an attribute.
 *
 * @param state     CP state.
 * @param attribute Attribute whose array stride is wanted.
 *
 * @return Stride in bytes, or 0 for an invalid argument.
 */
uint32_t
gx_cp_array_stride(const gx_cp_state *state, gx_attr attribute);
