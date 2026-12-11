/**
 * @file
 * @brief Normalized draw packet produced from a GX FIFO stream.
 *
 * The first packet format covers the deliberate GX triangle fixture: direct
 * float XYZ positions and direct RGBA8 vertex colours. Keeping the packet
 * small makes the host decoder and the target replay independently testable;
 * wider GX attribute support belongs in later packet versions.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gx/fifo.h"

/** Maximum vertices in one first-stage packet. */
#define GX_PACKET_MAX_VERTICES 64u
/** On-disk packet magic, big-endian. */
#define GX_PACKET_MAGIC 0x47585031u
/** On-disk packet format version. */
#define GX_PACKET_VERSION 1u
/** Serialized header size in bytes. */
#define GX_PACKET_HEADER_SIZE 20u

/** One normalized vertex. */
typedef struct gx_vertex
{
   float position[3]; /**< Object/world position. */
   uint8_t color[4];  /**< RGBA, unnormalized 0-255. */
} gx_vertex;

/** Normalized draw command. */
typedef struct gx_draw_packet
{
   uint32_t primitive; /**< #gx_primitive value. */
   uint32_t vertex_count;
   uint32_t vertex_stride; /**< Bytes per source vertex. */
   gx_vertex vertices[GX_PACKET_MAX_VERTICES];
} gx_draw_packet;

/** Builder state passed as the decoder callback user pointer. */
typedef struct gx_packet_builder
{
   gx_fifo_decoder *decoder; /**< Decoder whose CP state describes the draw. */
   gx_draw_packet *packet;   /**< Destination packet. */
   bool failed;              /**< True if the stream used an unsupported shape. */
} gx_packet_builder;

/**
 * Bind a packet builder.
 *
 * @param builder Builder state.
 * @param decoder Decoder that will call ::gx_packet_builder_on_primitive.
 * @param packet  Destination packet, cleared by this call.
 *
 * @return true on success, false for NULL arguments.
 */
bool
gx_packet_builder_init(gx_packet_builder *builder,
                       gx_fifo_decoder *decoder,
                       gx_draw_packet *packet);

/**
 * FIFO primitive callback that appends one supported GX draw to the packet.
 *
 * Only VAT 0 with direct float XYZ positions and direct RGBA8 colour is
 * accepted. Unsupported primitives set ::gx_packet_builder.failed and leave
 * the packet's vertex_count at zero; they never read outside the supplied
 * vertex bytes.
 */
void
gx_packet_builder_on_primitive(void *user,
                                const gx_primitive_command *command,
                                const uint8_t *vertices);

/**
 * Convert one raw big-endian float to host float.
 *
 * Exposed for the packet decoder tests and the target packet loader.
 */
float
gx_packet_read_float(const uint8_t *bytes);

/**
 * Serialize a packet in the portable big-endian target format.
 *
 * @param packet   Packet to serialize.
 * @param buffer   Destination buffer.
 * @param capacity Destination capacity.
 * @param written  Receives the serialized size on success.
 *
 * @return true on success, false for invalid arguments or insufficient space.
 */
bool
gx_packet_serialize(const gx_draw_packet *packet,
                    uint8_t *buffer,
                    size_t capacity,
                    size_t *written);

/**
 * Parse a serialized packet.
 *
 * @param packet Packet to fill.
 * @param buffer Serialized bytes.
 * @param length Number of bytes available.
 *
 * @return true on success, false on a malformed or unsupported packet.
 */
bool
gx_packet_deserialize(gx_draw_packet *packet,
                      const uint8_t *buffer,
                      size_t length);
