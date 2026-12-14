/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief GX primitives to normalized clip-space frames, and their wire format.
 */

#include "gx/draw.h"

#include <string.h>

static void
write_be32(uint8_t *bytes, uint32_t value)
{
   bytes[0] = (uint8_t) (value >> 24);
   bytes[1] = (uint8_t) (value >> 16);
   bytes[2] = (uint8_t) (value >> 8);
   bytes[3] = (uint8_t) value;
}

static uint32_t
read_be32(const uint8_t *bytes)
{
   return ((uint32_t) bytes[0] << 24) | ((uint32_t) bytes[1] << 16) |
          ((uint32_t) bytes[2] << 8) | (uint32_t) bytes[3];
}

static void
write_float(uint8_t *bytes, float value)
{
   uint32_t bits;
   memcpy(&bits, &value, sizeof(bits));
   write_be32(bytes, bits);
}

static float
read_float(const uint8_t *bytes)
{
   const uint32_t bits = read_be32(bytes);
   float value;
   memcpy(&value, &bits, sizeof(value));
   return value;
}

static uint8_t
unit_to_u8(float value)
{
   if (!(value > 0.0f)) {
      return 0;
   }
   if (value >= 1.0f) {
      return 255;
   }
   return (uint8_t) (value * 255.0f + 0.5f);
}

void
gx_frame_clear(gx_frame *frame)
{
   if (frame) {
      frame->draw_count = 0;
      frame->vertex_count = 0;
      frame->flags = 0;
      frame->dropped_draws = 0;
   }
}

bool
gx_frame_builder_init(gx_frame_builder *builder,
                      gx_fifo_decoder *decoder,
                      gx_frame *frame)
{
   if (!builder || !decoder || !frame) {
      return false;
   }
   builder->decoder = decoder;
   builder->frame = frame;
   builder->last_error = GX_VERTEX_OK;
   builder->memory_read = NULL;
   builder->memory_user = NULL;
   gx_xf_reset(&builder->xf);
   gx_bp_reset(&builder->bp);
   gx_frame_clear(frame);
   return true;
}

void
gx_frame_builder_set_memory(gx_frame_builder *builder, gx_memory_read read, void *user)
{
   if (builder) {
      builder->memory_read = read;
      builder->memory_user = user;
   }
}

void
gx_frame_builder_on_bp(void *user, uint8_t command, uint32_t value)
{
   gx_frame_builder *builder = user;
   if (builder) {
      gx_bp_load(&builder->bp, command, value);
   }
}

void
gx_frame_builder_on_xf(void *user, uint16_t address, const uint8_t *values, unsigned count)
{
   gx_frame_builder *builder = user;
   if (builder) {
      gx_xf_load(&builder->xf, address, values, count);
   }
}

void
gx_frame_builder_on_primitive(void *user,
                              const gx_primitive_command *command,
                              const uint8_t *vertices)
{
   gx_frame_builder *builder = user;
   if (!builder || !builder->frame) {
      return;
   }
   gx_frame *frame = builder->frame;
   if (!builder->decoder || !command || !vertices || command->count == 0 ||
       command->primitive > GX_PRIMITIVE_POINTS) {
      frame->dropped_draws++;
      builder->last_error = GX_VERTEX_INVALID_ARGUMENT;
      return;
   }
   if (frame->draw_count >= GX_FRAME_MAX_DRAWS ||
       command->count > GX_FRAME_MAX_VERTICES - frame->vertex_count) {
      frame->dropped_draws++;
      builder->last_error = GX_VERTEX_SHORT;
      return;
   }

   const gx_cp_state *cp = &builder->decoder->cp;
   const uint32_t first = frame->vertex_count;
   bool transformed = true;
   for (uint32_t i = 0; i < command->count; i++) {
      gx_vertex vertex;
      const gx_vertex_status status =
         gx_vertex_decode_indexed(cp, command->vat, vertices + i * command->vertex_size,
                                  command->vertex_size, builder->memory_read,
                                  builder->memory_user, &vertex);
      if (status != GX_VERTEX_OK) {
         /* Roll back: the draw is all or nothing. */
         frame->vertex_count = first;
         frame->dropped_draws++;
         builder->last_error = status;
         return;
      }

      const uint32_t matrix = vertex.present[GX_ATTR_POSMTXIDX]
                                 ? vertex.matrix_index[0]
                                 : (cp->matrix_index_a & 0x3Fu);
      gx_frame_vertex *out = &frame->vertices[frame->vertex_count++];
      if (!gx_xf_transform_position(&builder->xf, matrix, vertex.position, out->position)) {
         transformed = false;
      }
      if (vertex.present[GX_ATTR_CLR0]) {
         for (unsigned c = 0; c < 4; c++) {
            out->color[c] = unit_to_u8(vertex.colors[0][c]);
         }
      } else {
         memset(out->color, 0xFF, sizeof(out->color));
      }
   }

   gx_frame_draw *draw = &frame->draws[frame->draw_count++];
   draw->primitive = command->primitive;
   draw->first = first;
   draw->count = command->count;
   if (!transformed) {
      frame->flags |= GX_FRAME_FLAG_UNTRANSFORMED;
   }
}

size_t
gx_frame_serialized_size(const gx_frame *frame)
{
   if (!frame) {
      return 0;
   }
   return GX_PACKET_HEADER_SIZE + (size_t) frame->draw_count * GX_PACKET_DRAW_SIZE +
          (size_t) frame->vertex_count * GX_PACKET_VERTEX_SIZE;
}

bool
gx_frame_serialize(const gx_frame *frame, uint8_t *buffer, size_t capacity, size_t *written)
{
   if (!frame || !buffer || !written || frame->draw_count > GX_FRAME_MAX_DRAWS ||
       frame->vertex_count > GX_FRAME_MAX_VERTICES) {
      return false;
   }
   const size_t size = gx_frame_serialized_size(frame);
   if (capacity < size) {
      return false;
   }

   write_be32(buffer + 0, GX_PACKET_MAGIC);
   write_be32(buffer + 4, GX_PACKET_VERSION);
   write_be32(buffer + 8, frame->draw_count);
   write_be32(buffer + 12, frame->vertex_count);
   write_be32(buffer + 16, frame->flags);

   uint8_t *cursor = buffer + GX_PACKET_HEADER_SIZE;
   for (uint32_t i = 0; i < frame->draw_count; i++) {
      write_be32(cursor + 0, frame->draws[i].primitive);
      write_be32(cursor + 4, frame->draws[i].first);
      write_be32(cursor + 8, frame->draws[i].count);
      cursor += GX_PACKET_DRAW_SIZE;
   }
   for (uint32_t i = 0; i < frame->vertex_count; i++) {
      for (unsigned c = 0; c < 4; c++) {
         write_float(cursor + c * 4u, frame->vertices[i].position[c]);
      }
      memcpy(cursor + 16u, frame->vertices[i].color, 4);
      cursor += GX_PACKET_VERTEX_SIZE;
   }
   *written = size;
   return true;
}

bool
gx_frame_deserialize(gx_frame *frame, const uint8_t *buffer, size_t length)
{
   if (!frame || !buffer || length < GX_PACKET_HEADER_SIZE ||
       read_be32(buffer + 0) != GX_PACKET_MAGIC ||
       read_be32(buffer + 4) != GX_PACKET_VERSION) {
      return false;
   }
   const uint32_t draws = read_be32(buffer + 8);
   const uint32_t vertices = read_be32(buffer + 12);
   if (draws > GX_FRAME_MAX_DRAWS || vertices > GX_FRAME_MAX_VERTICES ||
       length < GX_PACKET_HEADER_SIZE + (size_t) draws * GX_PACKET_DRAW_SIZE +
                   (size_t) vertices * GX_PACKET_VERTEX_SIZE) {
      return false;
   }

   const uint8_t *cursor = buffer + GX_PACKET_HEADER_SIZE;
   for (uint32_t i = 0; i < draws; i++) {
      const uint32_t primitive = read_be32(cursor + 0);
      const uint32_t first = read_be32(cursor + 4);
      const uint32_t count = read_be32(cursor + 8);
      if (primitive > GX_PRIMITIVE_POINTS || count == 0 || first > vertices ||
          count > vertices - first) {
         return false;
      }
      frame->draws[i].primitive = primitive;
      frame->draws[i].first = first;
      frame->draws[i].count = count;
      cursor += GX_PACKET_DRAW_SIZE;
   }
   for (uint32_t i = 0; i < vertices; i++) {
      for (unsigned c = 0; c < 4; c++) {
         frame->vertices[i].position[c] = read_float(cursor + c * 4u);
      }
      memcpy(frame->vertices[i].color, cursor + 16u, 4);
      cursor += GX_PACKET_VERTEX_SIZE;
   }
   frame->draw_count = draws;
   frame->vertex_count = vertices;
   frame->flags = read_be32(buffer + 16);
   frame->dropped_draws = 0;
   return true;
}
