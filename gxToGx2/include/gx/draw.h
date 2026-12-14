/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Normalized GX frames: the draws between two frame boundaries, in
 *        clip space, ready for a GX2 replay.
 *
 * A frame builder sits on a FIFO decoder. It shadows XF state, and for every
 * primitive it decodes the vertices, takes the positions through the loaded
 * position matrix, projection and viewport to clip space, and appends them to
 * one shared vertex pool. The renderer then needs no GX knowledge beyond the
 * primitive type: one vertex buffer, one draw per GX primitive.
 *
 * Covered: direct vertex attributes in any VAT and format that
 * gx_vertex_decode() handles, indexed attributes once a memory accessor is
 * set with gx_frame_builder_set_memory(), per-vertex or default position
 * matrices, perspective and orthographic projections, and the viewport. Not
 * yet covered: lighting, texturing and TEV; the colour is vertex colour 0, or
 * opaque white without one. The builder does shadow BP state (textures, TEV,
 * blending) in gx_frame_builder.bp so a renderer can ask what a draw needs.
 *
 * The serialized form (packet version 2) is big-endian:
 *
 *     header   magic 'GXP1', version 2, draw count, vertex count, flags
 *     draws    primitive, first vertex, vertex count      (12 bytes each)
 *     vertices clip x, y, z, w as floats, then RGBA8      (20 bytes each)
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gx/bp_state.h"
#include "gx/fifo.h"
#include "gx/vertex.h"
#include "gx/xf_state.h"

/** Serialized magic, big-endian ('GXP1'). */
#define GX_PACKET_MAGIC 0x47585031u
/** Serialized format version. */
#define GX_PACKET_VERSION 2u
/** Serialized header size in bytes. */
#define GX_PACKET_HEADER_SIZE 20u
/** Serialized bytes per draw. */
#define GX_PACKET_DRAW_SIZE 12u
/** Serialized bytes per vertex. */
#define GX_PACKET_VERTEX_SIZE 20u

/** Frame flag: at least one draw had no projection loaded, so its positions
 *  are untransformed object coordinates. */
#define GX_FRAME_FLAG_UNTRANSFORMED 0x1u

/** Draws one frame can hold. */
#define GX_FRAME_MAX_DRAWS 512u
/** Vertices one frame can hold across all of its draws. */
#define GX_FRAME_MAX_VERTICES 16384u

/** One vertex in clip space. */
typedef struct gx_frame_vertex
{
   float position[4]; /**< Clip-space x, y, z, w (GX2 depth convention). */
   uint8_t color[4];  /**< RGBA8. */
} gx_frame_vertex;

/** One GX primitive. */
typedef struct gx_frame_draw
{
   uint32_t primitive; /**< #gx_primitive. */
   uint32_t first;     /**< First vertex in the frame's pool. */
   uint32_t count;     /**< Vertices in this draw. */
} gx_frame_draw;

/** The draws of one frame. */
typedef struct gx_frame
{
   uint32_t draw_count;
   uint32_t vertex_count;
   uint32_t flags;          /**< GX_FRAME_FLAG_* bits. */
   uint32_t dropped_draws;  /**< Draws skipped: unsupported or no room. */
   gx_frame_draw draws[GX_FRAME_MAX_DRAWS];
   gx_frame_vertex vertices[GX_FRAME_MAX_VERTICES];
} gx_frame;

/** Builder state; pass it as the decoder callbacks' user pointer. */
typedef struct gx_frame_builder
{
   gx_fifo_decoder *decoder; /**< Decoder whose CP state describes the draws. */
   gx_xf_state xf;           /**< XF shadow, fed by gx_frame_builder_on_xf(). */
   gx_bp_state bp;           /**< BP shadow, fed by gx_frame_builder_on_bp(). */
   gx_frame *frame;          /**< Frame being filled. */
   gx_vertex_status last_error; /**< Why the last dropped draw was dropped. */
   gx_memory_read memory_read; /**< Guest memory for indexed attributes, or NULL. */
   void *memory_user;        /**< Passed to memory_read. */
} gx_frame_builder;

/** Empty a frame. */
void
gx_frame_clear(gx_frame *frame);

/**
 * Bind a builder to a decoder and a destination frame. The frame is cleared;
 * the XF shadow is reset.
 *
 * @return true on success, false for NULL arguments.
 */
bool
gx_frame_builder_init(gx_frame_builder *builder,
                      gx_fifo_decoder *decoder,
                      gx_frame *frame);

/**
 * Give the builder access to guest memory so indexed vertex attributes can be
 * resolved. Without it (the default) indexed draws are dropped with
 * #GX_VERTEX_INDEXED.
 *
 * @param builder Builder from gx_frame_builder_init().
 * @param read    Accessor, or NULL to forget a previous one.
 * @param user    Passed to @p read.
 */
void
gx_frame_builder_set_memory(gx_frame_builder *builder, gx_memory_read read, void *user);

/** FIFO BP-load callback: updates the builder's BP shadow. */
void
gx_frame_builder_on_bp(void *user, uint8_t command, uint32_t value);

/** FIFO XF-load callback: updates the builder's XF shadow. */
void
gx_frame_builder_on_xf(void *user, uint16_t address, const uint8_t *values, unsigned count);

/**
 * FIFO primitive callback: decodes, transforms and appends one draw.
 *
 * A draw whose vertices cannot be decoded, or that does not fit, is counted in
 * gx_frame.dropped_draws and leaves the frame otherwise unchanged.
 */
void
gx_frame_builder_on_primitive(void *user,
                              const gx_primitive_command *command,
                              const uint8_t *vertices);

/** Serialized size of a frame in bytes. */
size_t
gx_frame_serialized_size(const gx_frame *frame);

/**
 * Serialize a frame in the big-endian packet format.
 *
 * @return true on success, false for invalid arguments or too small a buffer.
 */
bool
gx_frame_serialize(const gx_frame *frame, uint8_t *buffer, size_t capacity, size_t *written);

/**
 * Parse a serialized frame, rejecting anything malformed: wrong magic or
 * version, counts over the limits, draws outside the vertex pool, unknown
 * primitives or truncated data.
 *
 * @return true on success.
 */
bool
gx_frame_deserialize(gx_frame *frame, const uint8_t *buffer, size_t length);
