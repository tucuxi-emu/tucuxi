/**
 * @file
 * @brief First-stage GX primitive to normalized packet conversion.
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

float
gx_packet_read_float(const uint8_t *bytes)
{
   const uint32_t bits = ((uint32_t) bytes[0] << 24) |
                         ((uint32_t) bytes[1] << 16) |
                         ((uint32_t) bytes[2] << 8) |
                         (uint32_t) bytes[3];
   float value;
   memcpy(&value, &bits, sizeof(value));
   return value;
}

bool
gx_packet_builder_init(gx_packet_builder *builder,
                       gx_fifo_decoder *decoder,
                       gx_draw_packet *packet)
{
   if (!builder || !decoder || !packet) {
      return false;
   }

   memset(packet, 0, sizeof(*packet));
   builder->decoder = decoder;
   builder->packet = packet;
   builder->failed = false;
   return true;
}

void
gx_packet_builder_on_primitive(void *user,
                                const gx_primitive_command *command,
                                const uint8_t *vertices)
{
   gx_packet_builder *builder = user;
   gx_attribute position;
   gx_attribute color;
   gx_draw_packet *packet;

   if (!builder || !builder->decoder || !builder->packet || !command ||
       !vertices) {
      if (builder) {
         builder->failed = true;
      }
      return;
   }
   packet = builder->packet;

   if (command->primitive != GX_PRIMITIVE_TRIANGLES ||
       command->vat != 0u ||
       command->count == 0u ||
       command->count > GX_PACKET_MAX_VERTICES ||
       command->vertex_size != 16u) {
      builder->failed = true;
      return;
   }
   if (!gx_cp_attribute(&builder->decoder->cp, command->vat, GX_ATTR_POS,
                        &position) ||
       !gx_cp_attribute(&builder->decoder->cp, command->vat, GX_ATTR_CLR0,
                        &color) ||
       position.source != GX_ATTR_DIRECT ||
       position.components != 3u ||
       position.component_format != GX_COMPONENT_F32 ||
       color.source != GX_ATTR_DIRECT ||
       color.components != 4u ||
       color.color_format != GX_COLOR_RGBA8888) {
      builder->failed = true;
      return;
   }

   packet->primitive = command->primitive;
   packet->vertex_count = command->count;
   packet->vertex_stride = command->vertex_size;

   for (uint32_t i = 0; i < command->count; i++) {
      const uint8_t *source = vertices + i * command->vertex_size;
      gx_vertex *destination = &packet->vertices[i];
      destination->position[0] = gx_packet_read_float(source + 0);
      destination->position[1] = gx_packet_read_float(source + 4);
      destination->position[2] = gx_packet_read_float(source + 8);
      memcpy(destination->color, source + 12, sizeof(destination->color));
   }
}

bool
gx_packet_serialize(const gx_draw_packet *packet,
                    uint8_t *buffer,
                    size_t capacity,
                    size_t *written)
{
   if (!packet || !buffer || !written ||
       packet->vertex_count > GX_PACKET_MAX_VERTICES ||
       packet->vertex_stride != 16u) {
      return false;
   }
   const size_t size = GX_PACKET_HEADER_SIZE + packet->vertex_count * 16u;
   if (capacity < size) {
      return false;
   }

   write_be32(buffer + 0, GX_PACKET_MAGIC);
   write_be32(buffer + 4, GX_PACKET_VERSION);
   write_be32(buffer + 8, packet->primitive);
   write_be32(buffer + 12, packet->vertex_count);
   write_be32(buffer + 16, packet->vertex_stride);

   for (uint32_t i = 0; i < packet->vertex_count; i++) {
      uint8_t *vertex = buffer + GX_PACKET_HEADER_SIZE + i * 16u;
      for (unsigned component = 0; component < 3; component++) {
         uint32_t bits;
         memcpy(&bits, &packet->vertices[i].position[component],
                sizeof(bits));
         write_be32(vertex + component * 4u, bits);
      }
      memcpy(vertex + 12u, packet->vertices[i].color, 4);
   }
   *written = size;
   return true;
}

bool
gx_packet_deserialize(gx_draw_packet *packet,
                      const uint8_t *buffer,
                      size_t length)
{
   if (!packet || !buffer || length < GX_PACKET_HEADER_SIZE ||
       read_be32(buffer + 0) != GX_PACKET_MAGIC ||
       read_be32(buffer + 4) != GX_PACKET_VERSION) {
      return false;
   }
   const uint32_t primitive = read_be32(buffer + 8);
   const uint32_t count = read_be32(buffer + 12);
   const uint32_t stride = read_be32(buffer + 16);
   if (primitive > GX_PRIMITIVE_POINTS || count > GX_PACKET_MAX_VERTICES ||
       stride != 16u ||
       length < GX_PACKET_HEADER_SIZE + count * 16u) {
      return false;
   }

   memset(packet, 0, sizeof(*packet));
   packet->primitive = primitive;
   packet->vertex_count = count;
   packet->vertex_stride = stride;
   for (uint32_t i = 0; i < count; i++) {
      const uint8_t *vertex = buffer + GX_PACKET_HEADER_SIZE + i * 16u;
      for (unsigned component = 0; component < 3; component++) {
         packet->vertices[i].position[component] =
            gx_packet_read_float(vertex + component * 4u);
      }
      memcpy(packet->vertices[i].color, vertex + 12u, 4);
   }
   return true;
}
